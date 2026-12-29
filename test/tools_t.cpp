/*
 *    Copyright 2012, 2013 Thomas Schöps
 *    Copyright 2015-2020, 2025 Kai Pastor
 *    Copyright 2025 Matthias Kühlewein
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


#include "tools_t.h"

#include <memory>
#include <vector>

#include <Qt>
#include <QtGlobal>
#include <QtMath>
#include <QtTest>
#include <QApplication>
#include <QColor>
#include <QDir>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPainter>
#include <QPoint>
#include <QPointF>
#include <QPushButton>
#include <QRectF>
#include <QStatusBar>
#include <QString>
#include <QTemporaryDir>
#include <QToolBar>

#include "core/map.h"
#include "core/map_color.h"
#include "core/map_coord.h"
#include "core/map_part.h"
#include "core/map_view.h"
#include "core/objects/object.h"
#include "core/objects/object_query.h"
#include "core/objects/text_object.h"
#include "core/symbols/area_symbol.h"
#include "core/symbols/combined_symbol.h"
#include "core/symbols/line_symbol.h"
#include "core/symbols/point_symbol.h"
#include "core/symbols/symbol.h"
#include "core/symbols/text_symbol.h"
#include "global.h"
#include "gui/main_window.h"
#include "gui/map/map_dialog_calibrate.h"
#include "gui/map/map_editor.h"
#include "gui/map/map_find_feature.h"
#include "gui/map/map_widget.h"
#include "gui/widgets/object_properties_widget.h"
#include "gui/widgets/symbol_widget.h"
#include "import/raster_object_extractor.h"
#include "templates/paint_on_template_feature.h"
#include "templates/template.h"
#include "templates/template_image.h"
#include "tools/edit_line_tool.h"
#include "tools/edit_point_tool.h"
#include "tools/edit_tool.h"
#include "tools/import_object_tool.h"
#include "tools/measure_tool.h"
#include "undo/undo_manager.h"
#include "util/util.h"

using namespace OpenOrienteering;


/// Creates a test map and provides pointers to specific map elements.
/// NOTE: delete the map manually in case its ownership is not transferred to a MapEditorController or similar!
struct TestMap
{
	Map* map;
	
	LineSymbol* line_symbol;
	PathObject* line_object;
	
	TestMap();
	~TestMap();
};


/// Creates a test map editor and provides related pointers.
struct TestMapEditor
{
	MainWindow* window;
	MapEditorController* editor;
	MapWidget* map_widget;
	
	TestMapEditor(Map* map);
	TestMapEditor(const TestMapEditor&) = delete;
	TestMapEditor& operator=(const TestMapEditor&) = delete;
	~TestMapEditor();
	
	void simulateClick(const QPoint& pos);
	void simulateClick(const QPointF& pos);
	void simulateDrag(const QPoint& start_pos, const QPoint& end_pos);
	void simulateDrag(const QPointF& start_pos, const QPointF& end_pos);
};


// ### TestMap ###

TestMap::TestMap()
{
	MapCoord coord;
	
	map = new Map();
	
	auto black = new MapColor();
	black->setCmyk(MapColorCmyk(0.0f, 0.0f, 0.0f, 1.0f));
	black->setOpacity(1.0f);
	black->setName(QString::fromLatin1("black"));
	map->addColor(black, 0);
	
	line_symbol = new LineSymbol();
	line_symbol->setLineWidth(1);
	line_symbol->setColor(black);
	map->addSymbol(line_symbol, 0);
	
	line_object = new PathObject(line_symbol);
	line_object->addCoordinate(MapCoord(10, 10));
	coord = MapCoord(20, 10);
	coord.setCurveStart(true);
	line_object->addCoordinate(coord);
	line_object->addCoordinate(MapCoord(20, 20));
	line_object->addCoordinate(MapCoord(30, 20));
	line_object->addCoordinate(MapCoord(30, 10));
	map->addObject(line_object);
	
	// TODO: fill map with more content as needed
}

TestMap::~TestMap() = default;


// ### TestMapEditor ###

TestMapEditor::TestMapEditor(Map* map)
{
	window = new MainWindow();
	editor = new MapEditorController(MapEditorController::MapEditor, map);
	window->setController(editor);
	map_widget = editor->getMainWidget();
}

TestMapEditor::~TestMapEditor()
{
	// The window may still be referred to by tools which are scheduled for
	// deleteLater(), so we need to postpone the window deletion, too.
	window->deleteLater();
}

void TestMapEditor::simulateClick(const QPoint& pos)
{
	QTest::mouseClick(map_widget, Qt::LeftButton, {}, pos);
}

void TestMapEditor::simulateClick(const QPointF& pos)
{
	simulateClick(pos.toPoint());
}

void TestMapEditor::simulateDrag(const QPoint& start_pos, const QPoint& end_pos)
{
	QTest::mousePress(map_widget, Qt::LeftButton, {}, start_pos);
	
	// NOTE: the implementation of QTest::mouseMove() does not seem to work (tries to set the real cursor position ...)
	//QTest::mouseMove(map_widget, end_pos);
	// Use manual workaround instead which sends an event directly:
	QMouseEvent event(QEvent::MouseMove, end_pos, map_widget->mapToGlobal(end_pos), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
	QApplication::sendEvent(map_widget, &event);
	
	QTest::mouseRelease(map_widget, Qt::LeftButton, {}, end_pos);
}

void TestMapEditor::simulateDrag(const QPointF& start_pos, const QPointF& end_pos)
{
	simulateDrag(start_pos.toPoint(), end_pos.toPoint());
}


namespace {

bool pathHasEndpoints(const PathObject* path, qreal x0, qreal y0, qreal x1, qreal y1)
{
	if (!path || path->getCoordinateCount() != MapCoordVector::size_type(2))
		return false;
	const auto c0 = path->getCoordinate(0);
	const auto c1 = path->getCoordinate(1);
	const bool forward = qAbs(c0.x() - x0) < 0.01 && qAbs(c0.y() - y0) < 0.01
	                     && qAbs(c1.x() - x1) < 0.01 && qAbs(c1.y() - y1) < 0.01;
	const bool backward = qAbs(c0.x() - x1) < 0.01 && qAbs(c0.y() - y1) < 0.01
	                      && qAbs(c1.x() - x0) < 0.01 && qAbs(c1.y() - y0) < 0.01;
	return forward || backward;
}

}  // namespace


// ### ToolsTest ###

void ToolsTest::initTestCase()
{
	Q_INIT_RESOURCE(resources);
	doStaticInitializations();
}


void ToolsTest::editTool()
{
	// Initialization
	TestMap map;
	TestMapEditor editor(map.map);
	EditTool* tool = new EditPointTool(editor.editor, nullptr);	// TODO: Refactor EditTool: MapEditorController and SymbolWidget pointers could be unnecessary
	editor.editor->setTool(tool);
	
	// Move the first coordinate of the line object
	const MapWidget* map_widget = editor.map_widget;
	const PathObject* object = map.line_object;
	
	QPointF drag_start_pos = map_widget->mapToViewport(object->getCoordinate(0));
	QPointF drag_end_pos = drag_start_pos + QPointF(0, -50);
	
	// Clear selection.
	map.map->clearObjectSelection(false);
	QVERIFY(map.map->selectedObjects().empty());
	
	// Click to select the object
	editor.simulateClick(drag_start_pos);
	QCOMPARE(map.map->getFirstSelectedObject(), object);
	
	// Drag the coordinate to the new position
	editor.simulateDrag(drag_start_pos, drag_end_pos);
	
	// Check position deviation
	QPointF difference = map_widget->mapToViewport(object->getCoordinate(0)) - drag_end_pos;
	QCOMPARE(qMax(qAbs(difference.x()), 0.1), 0.1);
	QCOMPARE(qMax(qAbs(difference.y()), 0.1), 0.1);
	
	// Cleanup
	editor.editor->setTool(nullptr);
}

void ToolsTest::keyboardMoveRedraw()
{
	TestMap map;
	TestMapEditor editor(map.map);
	editor.editor->setTool(new EditPointTool(editor.editor, nullptr));
	map.map->addObjectToSelection(map.line_object, true);

	QSignalSpy edited(map.map, &Map::selectedObjectEdited);
	const auto initial_extent = map.line_object->getExtent();
	const auto initial_position = editor.map_widget->mapToViewport(map.line_object->getCoordinate(0));
	QKeyEvent press(QEvent::KeyPress, Qt::Key_Right, Qt::NoModifier);

	for (int step = 1; step <= 2; ++step)
	{
		QVERIFY(editor.map_widget->keyPressEventFilter(&press));
		QCOMPARE(edited.count(), step);
		QVERIFY(!map.line_object->isOutputDirty());
		const auto position = editor.map_widget->mapToViewport(map.line_object->getCoordinate(0));
		QVERIFY(qAbs(position.x() - initial_position.x() - 10 * step) < 0.1);
		QVERIFY(map.line_object->getExtent().left() > initial_extent.left());
		QRectF selection_extent;
		map.map->includeSelectionRect(selection_extent);
		QCOMPARE(selection_extent, map.line_object->getExtent());
	}

	QKeyEvent finish(QEvent::KeyPress, Qt::Key_Shift, Qt::ShiftModifier);
	editor.map_widget->keyPressEventFilter(&finish);
	editor.editor->setTool(nullptr);
}

void ToolsTest::contextMenu()
{
	TestMap map;
	TestMapEditor editor(map.map);
	
	auto* menu = qobject_cast<QMenu*>(editor.map_widget->getContextMenu());
	QVERIFY(menu);
	
	const auto actions = menu->actions();
	for (const char* id : {"undo", "redo", "cut", "copy", "paste", "paste-original", "delete", "duplicate",
	                       "select-all", "select-nothing", "invert-selection", "objectproperties",
	                       "editobjects", "drawpoint", "drawpath", "drawrectangle", "cutobject", "cuthole",
	                       "switchdashes", "connectpaths", "copy-coords"})
	{
		auto* action = editor.editor->getAction(id);
		QVERIFY2(action, id);
		QVERIFY2(actions.contains(action), id);
	}
	
	auto* properties_action = editor.editor->getAction("objectproperties");
	bool in_view_menu = false;
	for (auto* menu_action : editor.window->menuBar()->actions())
	{
		if (auto* menubar_menu = menu_action->menu())
			in_view_menu |= menubar_menu->actions().contains(properties_action);
	}
	QVERIFY(in_view_menu);
	
	bool in_toolbar = false;
	for (auto* associated_widget : properties_action->associatedWidgets())
		in_toolbar |= (qobject_cast<QToolBar*>(associated_widget) != nullptr);
	QVERIFY(in_toolbar);
}

void ToolsTest::connectPathsTwoObjects()
{
	TestMap map;
	TestMapEditor editor(map.map);
	QVERIFY(editor.editor->getAction("connectpaths"));
	map.map->getCurrentPart()->deleteObject(map.line_object);
	map.line_object = nullptr;
	
	auto reset = [&map]() {
		map.map->clearObjectSelection(false);
		auto* part = map.map->getCurrentPart();
		while (part->getNumObjects() > 0)
			part->deleteObject(0);
	};
	auto add_path = [&map](const std::vector<MapCoord>& coords) {
		auto* path = new PathObject(map.line_symbol);
		for (const auto& coord : coords)
			path->addCoordinate(coord);
		map.map->addObject(path);
		return path;
	};
	auto connect_selected = [&editor]() {
		editor.editor->getAction("connectpaths")->trigger();
	};
	auto verify_coords = [](const PathObject* path, const std::vector<MapCoord>& expected) {
		QCOMPARE(path->getCoordinateCount(), MapCoordVector::size_type(expected.size()));
		for (std::size_t i = 0; i < expected.size(); ++i)
		{
			const auto coord = path->getCoordinate(i);
			const auto expected_coord = expected[i];
			QVERIFY2(coord.nativeX() == expected_coord.nativeX() && coord.nativeY() == expected_coord.nativeY(),
			         qPrintable(QStringLiteral("coordinate %1 is (%2, %3), expected (%4, %5)")
			                    .arg(int(i))
			                    .arg(coord.nativeX()).arg(coord.nativeY())
			                    .arg(expected_coord.nativeX()).arg(expected_coord.nativeY())));
		}
	};
	
	// Two open lines with the same symbol, far apart: the nearest ends are
	// connected by a straight segment.
	PathObject* a = add_path({ MapCoord(0, 0), MapCoord(10, 0) });
	PathObject* b = add_path({ MapCoord(100, 0), MapCoord(110, 0) });
	map.map->addObjectToSelection(a, true);
	map.map->addObjectToSelection(b, true);
	QCOMPARE(map.map->getNumSelectedObjects(), 2);
	connect_selected();
	QCOMPARE(map.map->getNumObjects(), 1);
	QCOMPARE(map.map->getNumSelectedObjects(), 1);
	const PathObject* result = map.map->getFirstSelectedObject()->asPath();
	QVERIFY(result);
	QVERIFY(!result->isOutputDirty());
	QCOMPARE(result->getSymbol(), static_cast<const Symbol*>(map.line_symbol));
	QCOMPARE(result->parts().size(), PathPartVector::size_type(1));
	QVERIFY(!result->parts().front().isClosed());
	verify_coords(result, { MapCoord(0, 0), MapCoord(10, 0), MapCoord(100, 0), MapCoord(110, 0) });
	QVERIFY(!result->getCoordinate(1).isHolePoint());
	QVERIFY(!result->getCoordinate(1).isClosePoint());
	QVERIFY(!result->getCoordinate(2).isHolePoint());
	QVERIFY(!result->getCoordinate(2).isCurveStart());
	
	// Close but distinct ends: both end points remain, connected by a straight segment.
	reset();
	a = add_path({ MapCoord(0, 0), MapCoord(10, 0) });
	b = add_path({ MapCoord(10.05, 0.0), MapCoord(20, 0) });
	map.map->addObjectToSelection(a, true);
	map.map->addObjectToSelection(b, true);
	connect_selected();
	QCOMPARE(map.map->getNumObjects(), 1);
	QCOMPARE(map.map->getNumSelectedObjects(), 1);
	result = map.map->getFirstSelectedObject()->asPath();
	QVERIFY(result);
	QCOMPARE(result->parts().size(), PathPartVector::size_type(1));
	QVERIFY(!result->parts().front().isClosed());
	verify_coords(result, { MapCoord(0, 0), MapCoord(10, 0), MapCoord(10.05, 0.0), MapCoord(20, 0) });
	
	// All combinations of the chosen ends: first-first, first-last, last-first, last-last.
	struct OrientationCase
	{
		std::vector<MapCoord> a;
		std::vector<MapCoord> b;
		std::vector<MapCoord> expected;
	};
	const std::vector<OrientationCase> orientation_cases = {
		{ { MapCoord(0, 0), MapCoord(10, 0) }, { MapCoord(1, 0), MapCoord(20, 0) },
		  { MapCoord(10, 0), MapCoord(0, 0), MapCoord(1, 0), MapCoord(20, 0) } },
		{ { MapCoord(0, 0), MapCoord(10, 0) }, { MapCoord(20, 30), MapCoord(1, 0) },
		  { MapCoord(10, 0), MapCoord(0, 0), MapCoord(1, 0), MapCoord(20, 30) } },
		{ { MapCoord(0, 5), MapCoord(10, 5) }, { MapCoord(11, 5), MapCoord(30, 5) },
		  { MapCoord(0, 5), MapCoord(10, 5), MapCoord(11, 5), MapCoord(30, 5) } },
		{ { MapCoord(0, 5), MapCoord(10, 5) }, { MapCoord(30, 5), MapCoord(11, 5) },
		  { MapCoord(0, 5), MapCoord(10, 5), MapCoord(11, 5), MapCoord(30, 5) } },
	};
	for (const auto& orientation : orientation_cases)
	{
		reset();
		a = add_path(orientation.a);
		b = add_path(orientation.b);
		map.map->addObjectToSelection(a, true);
		map.map->addObjectToSelection(b, true);
		connect_selected();
		QCOMPARE(map.map->getNumObjects(), 1);
		QCOMPARE(map.map->getNumSelectedObjects(), 1);
		result = map.map->getFirstSelectedObject()->asPath();
		QVERIFY(result);
		QCOMPARE(result->getSymbol(), static_cast<const Symbol*>(map.line_symbol));
		QCOMPARE(result->parts().size(), PathPartVector::size_type(1));
		QVERIFY(!result->parts().front().isClosed());
		verify_coords(result, orientation.expected);
	}
	
	// Coinciding ends are collapsed to a single point without a zero-length segment.
	reset();
	a = add_path({ MapCoord(0, 0), MapCoord(10, 0) });
	b = add_path({ MapCoord(10, 0), MapCoord(20, 0) });
	map.map->addObjectToSelection(a, true);
	map.map->addObjectToSelection(b, true);
	connect_selected();
	QCOMPARE(map.map->getNumObjects(), 1);
	QCOMPARE(map.map->getNumSelectedObjects(), 1);
	result = map.map->getFirstSelectedObject()->asPath();
	QVERIFY(result);
	QCOMPARE(result->parts().size(), PathPartVector::size_type(1));
	QVERIFY(!result->parts().front().isClosed());
	verify_coords(result, { MapCoord(0, 0), MapCoord(10, 0), MapCoord(20, 0) });
	QVERIFY(!result->getCoordinate(1).isHolePoint());
	for (MapCoordVector::size_type i = 1; i < result->getCoordinateCount(); ++i)
	{
		const auto prev = result->getCoordinate(i - 1);
		const auto coord = result->getCoordinate(i);
		QVERIFY(prev.nativeX() != coord.nativeX() || prev.nativeY() != coord.nativeY());
	}
	
	// Different symbols are not connected.
	reset();
	auto* other_symbol = new LineSymbol();
	other_symbol->setLineWidth(1);
	other_symbol->setColor(map.map->getColor(0));
	map.map->addSymbol(other_symbol, 1);
	a = add_path({ MapCoord(0, 0), MapCoord(10, 0) });
	auto* other = new PathObject(other_symbol);
	other->addCoordinate(MapCoord(10, 0));
	other->addCoordinate(MapCoord(20, 0));
	map.map->addObject(other);
	map.map->addObjectToSelection(a, true);
	map.map->addObjectToSelection(other, true);
	connect_selected();
	QCOMPARE(map.map->getNumObjects(), 2);
	QCOMPARE(map.map->getNumSelectedObjects(), 2);
	verify_coords(a, { MapCoord(0, 0), MapCoord(10, 0) });
	verify_coords(other, { MapCoord(10, 0), MapCoord(20, 0) });
}

void ToolsTest::connectPathsUndoRedo()
{
	TestMap map;
	TestMapEditor editor(map.map);
	map.map->getCurrentPart()->deleteObject(map.line_object);
	map.line_object = nullptr;
	
	auto add_path = [&map](const std::vector<MapCoord>& coords) {
		auto* path = new PathObject(map.line_symbol);
		for (const auto& coord : coords)
			path->addCoordinate(coord);
		map.map->addObject(path);
		return path;
	};
	auto* a = add_path({ MapCoord(0, 0), MapCoord(10, 0) });
	auto* b = add_path({ MapCoord(100, 0), MapCoord(110, 0) });
	map.map->addObjectToSelection(a, true);
	map.map->addObjectToSelection(b, true);
	auto* action = editor.editor->getAction("connectpaths");
	QVERIFY(action);
	action->trigger();
	QCOMPARE(map.map->getNumObjects(), 1);
	QCOMPARE(map.map->getNumSelectedObjects(), 1);
	
	// One undo restores both original objects and their selection.
	QVERIFY(map.map->undoManager().undo());
	QCOMPARE(map.map->getNumObjects(), 2);
	QCOMPARE(map.map->getNumSelectedObjects(), 2);
	std::vector<PathObject*> restored;
	for (auto* object : map.map->selectedObjects())
	{
		QVERIFY(object->getType() == Object::Path);
		restored.push_back(object->asPath());
	}
	QCOMPARE(restored.size(), std::size_t(2));
	auto find_by_first_x = [&restored](qint32 native_x) -> const PathObject* {
		for (const auto* path : restored)
		{
			if (path->getCoordinate(0).nativeX() == native_x)
				return path;
		}
		return nullptr;
	};
	const PathObject* restored_a = find_by_first_x(0);
	const PathObject* restored_b = find_by_first_x(100000);
	QVERIFY(restored_a);
	QVERIFY(restored_b);
	QCOMPARE(restored_a->getSymbol(), static_cast<const Symbol*>(map.line_symbol));
	QCOMPARE(restored_b->getSymbol(), static_cast<const Symbol*>(map.line_symbol));
	QCOMPARE(restored_a->getCoordinateCount(), MapCoordVector::size_type(2));
	QCOMPARE(restored_b->getCoordinateCount(), MapCoordVector::size_type(2));
	QCOMPARE(restored_a->getCoordinate(0).nativeX(), 0);
	QCOMPARE(restored_a->getCoordinate(1).nativeX(), 10000);
	QCOMPARE(restored_b->getCoordinate(0).nativeX(), 100000);
	QCOMPARE(restored_b->getCoordinate(1).nativeX(), 110000);
	QCOMPARE(restored_a->parts().size(), PathPartVector::size_type(1));
	QCOMPARE(restored_b->parts().size(), PathPartVector::size_type(1));
	QVERIFY(!restored_a->parts().front().isClosed());
	QVERIFY(!restored_b->parts().front().isClosed());
	
	// Redo merges them again.
	QVERIFY(map.map->undoManager().redo());
	QCOMPARE(map.map->getNumObjects(), 1);
	QCOMPARE(map.map->getNumSelectedObjects(), 1);
	const PathObject* merged = map.map->getFirstSelectedObject()->asPath();
	QVERIFY(merged);
	QCOMPARE(merged->getSymbol(), static_cast<const Symbol*>(map.line_symbol));
	QCOMPARE(merged->parts().size(), PathPartVector::size_type(1));
	QVERIFY(!merged->parts().front().isClosed());
	QCOMPARE(merged->getCoordinateCount(), MapCoordVector::size_type(4));
	QCOMPARE(merged->getCoordinate(0).nativeX(), 0);
	QCOMPARE(merged->getCoordinate(1).nativeX(), 10000);
	QCOMPARE(merged->getCoordinate(2).nativeX(), 100000);
	QCOMPARE(merged->getCoordinate(3).nativeX(), 110000);
}

void ToolsTest::connectPathsMultiObjectAndMultipart()
{
	TestMap map;
	TestMapEditor editor(map.map);
	map.map->getCurrentPart()->deleteObject(map.line_object);
	map.line_object = nullptr;
	
	auto reset = [&map]() {
		map.map->clearObjectSelection(false);
		auto* part = map.map->getCurrentPart();
		while (part->getNumObjects() > 0)
			part->deleteObject(0);
	};
	auto add_path = [&map](const std::vector<MapCoord>& coords) {
		auto* path = new PathObject(map.line_symbol);
		for (const auto& coord : coords)
			path->addCoordinate(coord);
		map.map->addObject(path);
		return path;
	};
	auto connect_selected = [&editor]() {
		editor.editor->getAction("connectpaths")->trigger();
	};
	
	// Three lines with close ends: the threshold-based behavior merges them all.
	auto* l1 = add_path({ MapCoord(0, 0), MapCoord(10, 0) });
	auto* l2 = add_path({ MapCoord(10.05, 0.0), MapCoord(20, 0) });
	auto* l3 = add_path({ MapCoord(20.05, 0.0), MapCoord(30, 0) });
	map.map->addObjectToSelection(l1, true);
	map.map->addObjectToSelection(l2, true);
	map.map->addObjectToSelection(l3, true);
	QCOMPARE(map.map->getNumSelectedObjects(), 3);
	connect_selected();
	QCOMPARE(map.map->getNumObjects(), 1);
	QCOMPARE(map.map->getNumSelectedObjects(), 1);
	const PathObject* result = map.map->getFirstSelectedObject()->asPath();
	QVERIFY(result);
	QCOMPARE(result->getSymbol(), static_cast<const Symbol*>(map.line_symbol));
	QCOMPARE(result->parts().size(), PathPartVector::size_type(1));
	QVERIFY(!result->parts().front().isClosed());
	QCOMPARE(result->getCoordinateCount(), MapCoordVector::size_type(4));
	qreal min_x = result->getCoordinate(0).x();
	qreal max_x = min_x;
	for (MapCoordVector::size_type i = 1; i < result->getCoordinateCount(); ++i)
	{
		const auto x = result->getCoordinate(i).x();
		min_x = qMin(min_x, x);
		max_x = qMax(max_x, x);
	}
	QVERIFY(qAbs(min_x - 0.0) < 0.001);
	QVERIFY(qAbs(max_x - 30.0) < 0.001);
	
	// Three lines which are far apart stay unchanged.
	reset();
	l1 = add_path({ MapCoord(0, 0), MapCoord(10, 0) });
	l2 = add_path({ MapCoord(100, 0), MapCoord(110, 0) });
	l3 = add_path({ MapCoord(200, 0), MapCoord(210, 0) });
	map.map->addObjectToSelection(l1, true);
	map.map->addObjectToSelection(l2, true);
	map.map->addObjectToSelection(l3, true);
	connect_selected();
	QCOMPARE(map.map->getNumObjects(), 3);
	QCOMPARE(map.map->getNumSelectedObjects(), 3);
	QCOMPARE(l1->getCoordinateCount(), MapCoordVector::size_type(2));
	QCOMPARE(l2->getCoordinateCount(), MapCoordVector::size_type(2));
	QCOMPARE(l3->getCoordinateCount(), MapCoordVector::size_type(2));
	
	// Multi-part objects: the chosen open parts are joined, the other parts
	// (including closed ones) are preserved.
	reset();
	auto* a = new PathObject(map.line_symbol);
	a->addCoordinate(MapCoord(10, 0));
	a->addCoordinate(MapCoord(20.0, 0.0, MapCoord::HolePoint));
	a->addCoordinate(MapCoord(0, 20), true);
	a->addCoordinate(MapCoord(5, 20));
	a->addCoordinate(MapCoord(5, 25));
	a->addCoordinate(MapCoord(0, 25));
	a->addCoordinate(MapCoord(0.0, 20.0, MapCoord::ClosePoint));
	map.map->addObject(a);
	
	auto* b = new PathObject(map.line_symbol);
	b->addCoordinate(MapCoord(100, 0));
	b->addCoordinate(MapCoord(110.0, 0.0, MapCoord::HolePoint));
	b->addCoordinate(MapCoord(120, 10), true);
	b->addCoordinate(MapCoord(125, 10));
	b->addCoordinate(MapCoord(125, 15));
	b->addCoordinate(MapCoord(120, 15));
	b->addCoordinate(MapCoord(120.0, 10.0, MapCoord::ClosePoint));
	map.map->addObject(b);
	
	QCOMPARE(a->parts().size(), PathPartVector::size_type(2));
	QVERIFY(!a->parts()[0].isClosed());
	QVERIFY(a->parts()[1].isClosed());
	QCOMPARE(b->parts().size(), PathPartVector::size_type(2));
	QVERIFY(!b->parts()[0].isClosed());
	QVERIFY(b->parts()[1].isClosed());
	
	map.map->addObjectToSelection(a, true);
	map.map->addObjectToSelection(b, true);
	connect_selected();
	QCOMPARE(map.map->getNumObjects(), 1);
	QCOMPARE(map.map->getNumSelectedObjects(), 1);
	const PathObject* merged = map.map->getFirstSelectedObject()->asPath();
	QVERIFY(merged);
	QCOMPARE(merged->getSymbol(), static_cast<const Symbol*>(map.line_symbol));
	QCOMPARE(merged->parts().size(), PathPartVector::size_type(3));
	QVERIFY(!merged->parts()[0].isClosed());
	QVERIFY(merged->parts()[1].isClosed());
	QVERIFY(merged->parts()[2].isClosed());
	QCOMPARE(merged->parts()[0].size(), VirtualPath::size_type(4));
	QCOMPARE(merged->parts()[1].size(), VirtualPath::size_type(5));
	QCOMPARE(merged->parts()[2].size(), VirtualPath::size_type(5));
	QCOMPARE(merged->getCoordinate(0).nativeX(), 10000);
	QCOMPARE(merged->getCoordinate(1).nativeX(), 20000);
	QCOMPARE(merged->getCoordinate(2).nativeX(), 100000);
	QCOMPARE(merged->getCoordinate(3).nativeX(), 110000);
	QCOMPARE(merged->getCoordinate(4).nativeX(), 0);
	QCOMPARE(merged->getCoordinate(4).nativeY(), 20000);
	QCOMPARE(merged->getCoordinate(8).nativeX(), 0);
	QCOMPARE(merged->getCoordinate(8).nativeY(), 20000);
	QCOMPARE(merged->getCoordinate(9).nativeX(), 120000);
	QCOMPARE(merged->getCoordinate(9).nativeY(), 10000);
	QCOMPARE(merged->getCoordinate(13).nativeX(), 120000);
	QCOMPARE(merged->getCoordinate(13).nativeY(), 10000);
	QVERIFY(!merged->isOutputDirty());
	
	// Multi-part objects with reversed open parts: the part flags are kept
	// correct and the other parts are still preserved.
	reset();
	a = new PathObject(map.line_symbol);
	a->addCoordinate(MapCoord(0, 0));
	a->addCoordinate(MapCoord(10.0, 0.0, MapCoord::HolePoint));
	a->addCoordinate(MapCoord(0, 20), true);
	a->addCoordinate(MapCoord(5, 20));
	a->addCoordinate(MapCoord(5, 25));
	a->addCoordinate(MapCoord(0, 25));
	a->addCoordinate(MapCoord(0.0, 20.0, MapCoord::ClosePoint));
	map.map->addObject(a);
	
	b = new PathObject(map.line_symbol);
	b->addCoordinate(MapCoord(100, 0));
	b->addCoordinate(MapCoord(-0.5, 0.0, MapCoord::HolePoint));
	b->addCoordinate(MapCoord(120, 10), true);
	b->addCoordinate(MapCoord(125, 10));
	b->addCoordinate(MapCoord(125, 15));
	b->addCoordinate(MapCoord(120, 15));
	b->addCoordinate(MapCoord(120.0, 10.0, MapCoord::ClosePoint));
	map.map->addObject(b);
	
	map.map->addObjectToSelection(a, true);
	map.map->addObjectToSelection(b, true);
	connect_selected();
	QCOMPARE(map.map->getNumObjects(), 1);
	QCOMPARE(map.map->getNumSelectedObjects(), 1);
	merged = map.map->getFirstSelectedObject()->asPath();
	QVERIFY(merged);
	QCOMPARE(merged->getSymbol(), static_cast<const Symbol*>(map.line_symbol));
	QCOMPARE(merged->parts().size(), PathPartVector::size_type(3));
	QVERIFY(!merged->parts()[0].isClosed());
	QVERIFY(merged->parts()[1].isClosed());
	QVERIFY(merged->parts()[2].isClosed());
	QCOMPARE(merged->parts()[0].size(), VirtualPath::size_type(4));
	QCOMPARE(merged->parts()[1].size(), VirtualPath::size_type(5));
	QCOMPARE(merged->parts()[2].size(), VirtualPath::size_type(5));
	QCOMPARE(merged->getCoordinate(0).nativeX(), 10000);
	QCOMPARE(merged->getCoordinate(1).nativeX(), 0);
	QCOMPARE(merged->getCoordinate(2).nativeX(), -500);
	QCOMPARE(merged->getCoordinate(3).nativeX(), 100000);
	QCOMPARE(merged->getCoordinate(4).nativeX(), 0);
	QCOMPARE(merged->getCoordinate(4).nativeY(), 20000);
	QCOMPARE(merged->getCoordinate(9).nativeX(), 120000);
	QCOMPARE(merged->getCoordinate(9).nativeY(), 10000);
	QVERIFY(!merged->isOutputDirty());
}

void ToolsTest::objectProperties()
{
	TestMap map;
	ObjectPropertiesWidget widget(map.map);
	
	auto label_texts = [&widget]() {
		QStringList texts;
		for (auto* label : widget.findChildren<QLabel*>())
			texts.append(label->text());
		return texts;
	};
	
	auto* add_node_button = widget.findChild<QPushButton*>(QStringLiteral("objectPropertiesAddNodeButton"));
	auto* delete_node_button = widget.findChild<QPushButton*>(QStringLiteral("objectPropertiesDeleteNodeButton"));
	QVERIFY(add_node_button);
	QVERIFY(delete_node_button);
	QCOMPARE(add_node_button->text(), QStringLiteral("Add node"));
	QCOMPARE(delete_node_button->text(), QStringLiteral("Delete node"));
	QVERIFY(!add_node_button->isHidden());
	QVERIFY(!delete_node_button->isHidden());
	QVERIFY(!add_node_button->isEnabled());
	QVERIFY(!delete_node_button->isEnabled());
	
	QVERIFY(label_texts().contains(QString::fromLatin1("No object selected.")));
	
	map.map->addObjectToSelection(map.line_object, true);
	QVERIFY(add_node_button->isEnabled());
	QVERIFY(delete_node_button->isEnabled());
	const auto texts = label_texts();
	QVERIFY(texts.contains(QString::fromLatin1("Symbol")));
	QVERIFY(texts.contains(QString::fromLatin1("Object type")));
	QVERIFY(texts.contains(QString::fromLatin1("Rotation")));
	QVERIFY(texts.contains(QString::fromLatin1("Length")));
	QVERIFY(texts.contains(QString::fromLatin1("Points")));
	
	map.map->clearObjectSelection(true);
	QVERIFY(!add_node_button->isEnabled());
	QVERIFY(!delete_node_button->isEnabled());
	
	auto* point_symbol = new PointSymbol();
	map.map->addSymbol(point_symbol, 1);
	auto* point_object = new PointObject(point_symbol);
	point_object->setPosition(MapCoord(0, 0));
	map.map->addObject(point_object);
	map.map->addObjectToSelection(point_object, true);
	QVERIFY(!add_node_button->isEnabled());
	QVERIFY(!delete_node_button->isEnabled());
	map.map->clearObjectSelection(true);
	
	auto* text_symbol = new TextSymbol();
	map.map->addSymbol(text_symbol, 2);
	auto* text_object = new TextObject(text_symbol);
	text_object->setText(QStringLiteral("Text"));
	map.map->addObject(text_object);
	map.map->addObjectToSelection(text_object, true);
	QVERIFY(!add_node_button->isEnabled());
	QVERIFY(!delete_node_button->isEnabled());
	map.map->clearObjectSelection(true);
	
	auto* area_symbol = new AreaSymbol();
	map.map->addSymbol(area_symbol, 3);
	auto* area_object = new PathObject(area_symbol);
	area_object->addCoordinate(MapCoord(0, 0));
	area_object->addCoordinate(MapCoord(0, 10));
	area_object->addCoordinate(MapCoord(10, 10));
	area_object->addCoordinate(MapCoord(10, 0));
	area_object->addCoordinate(MapCoord(0.0, 0.0, MapCoord::ClosePoint));
	map.map->addObject(area_object);
	map.map->addObjectToSelection(area_object, true);
	QVERIFY(add_node_button->isEnabled());
	QVERIFY(delete_node_button->isEnabled());
	map.map->clearObjectSelection(true);
	
	auto* short_line = new PathObject(map.line_symbol);
	short_line->addCoordinate(MapCoord(0, 0));
	short_line->addCoordinate(MapCoord(10, 0));
	map.map->addObject(short_line);
	map.map->addObjectToSelection(short_line, true);
	QVERIFY(add_node_button->isEnabled());
	QVERIFY(!delete_node_button->isEnabled());
	map.map->clearObjectSelection(true);
	
	map.map->addObjectToSelection(map.line_object, true);
	map.map->addObjectToSelection(area_object, true);
	QCOMPARE(map.map->getNumSelectedObjects(), 2);
	QVERIFY(!add_node_button->isEnabled());
	QVERIFY(!delete_node_button->isEnabled());
	map.map->clearObjectSelection(true);
}

void ToolsTest::objectPropertiesNodeButtons()
{
	TestMap map;
	TestMapEditor editor(map.map);
	editor.window->show();
	QTest::qWait(50);
	
	auto* view = editor.map_widget->getMapView();
	view->setZoom(4.0);
	view->setCenter(MapCoord(20, 20));
	
	editor.editor->showObjectPropertiesWindow(true);
	auto* dock = editor.window->findChild<QDockWidget*>(QStringLiteral("Object properties dock widget"));
	QVERIFY(dock);
	auto* properties_widget = dock->findChild<ObjectPropertiesWidget*>();
	QVERIFY(properties_widget);
	auto* add_node_button = properties_widget->findChild<QPushButton*>(QStringLiteral("objectPropertiesAddNodeButton"));
	auto* delete_node_button = properties_widget->findChild<QPushButton*>(QStringLiteral("objectPropertiesDeleteNodeButton"));
	QVERIFY(add_node_button && delete_node_button);
	
	auto status_text = [&editor]() {
		QStringList texts;
		for (auto* label : editor.window->statusBar()->findChildren<QLabel*>())
			texts.append(label->text());
		return texts.join(QLatin1Char('\n'));
	};
	auto selected_path = [&map]() -> PathObject* {
		auto* object = map.map->getFirstSelectedObject();
		return object && object->getType() == Object::Path ? object->asPath() : nullptr;
	};
	auto coordinate_count = [&map]() {
		auto* path = map.map->getNumSelectedObjects() == 1 ? map.map->getFirstSelectedObject()->asPath() : nullptr;
		return path ? path->getCoordinateCount() : MapCoordVector::size_type(0);
	};
	auto has_coordinate_near = [](const PathObject* path, qreal x, qreal y) {
		for (MapCoordVector::size_type i = 0; i < path->getCoordinateCount(); ++i)
		{
			const auto coord = path->getCoordinate(i);
			if (qAbs(coord.x() - x) < 0.5 && qAbs(coord.y() - y) < 0.5)
				return true;
		}
		return false;
	};
	auto click_map = [&editor](const MapCoordF& pos) {
		const auto viewport_pos = editor.map_widget->mapToViewport(pos);
		editor.simulateClick(viewport_pos);
		QMouseEvent move(QEvent::MouseMove, viewport_pos.toPoint(), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
		QApplication::sendEvent(editor.map_widget, &move);
	};
	auto press_escape = [&editor]() {
		QKeyEvent press(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
		return editor.map_widget->keyPressEventFilter(&press);
	};
	
	// Add node: arms a one-shot mode and switches to the edit objects tool.
	map.map->addObjectToSelection(map.line_object, true);
	QVERIFY(add_node_button->isEnabled());
	QVERIFY(delete_node_button->isEnabled());
	add_node_button->click();
	auto* tool = qobject_cast<EditPointTool*>(editor.editor->getTool());
	QVERIFY(tool);
	QCOMPARE(tool->toolType(), MapEditorTool::EditPoint);
	QCOMPARE(tool->pendingNodeAction(), EditPointTool::PendingNodeAction::InsertNode);
	QVERIFY(status_text().contains(QStringLiteral("insert a node")));
	
	const auto initial_count = coordinate_count();
	QVERIFY(initial_count > 0);
	click_map(MapCoordF(15, 10));
	QCOMPARE(coordinate_count(), initial_count + 1);
	QVERIFY(has_coordinate_near(selected_path(), 15.0, 10.0));
	QCOMPARE(tool->pendingNodeAction(), EditPointTool::PendingNodeAction::None);
	QCOMPARE(map.map->getNumSelectedObjects(), 1);
	QVERIFY(!status_text().contains(QStringLiteral("insert a node")));
	
	// Undo and redo the insertion.
	map.map->undoManager().undo();
	QCOMPARE(coordinate_count(), initial_count);
	QVERIFY(!has_coordinate_near(selected_path(), 15.0, 10.0));
	QCOMPARE(map.map->getNumSelectedObjects(), 1);
	map.map->undoManager().redo();
	QCOMPARE(coordinate_count(), initial_count + 1);
	QVERIFY(has_coordinate_near(selected_path(), 15.0, 10.0));
	QCOMPARE(map.map->getNumSelectedObjects(), 1);
	
	// Clicking next to the object keeps the mode active.
	add_node_button->click();
	QCOMPARE(tool->pendingNodeAction(), EditPointTool::PendingNodeAction::InsertNode);
	click_map(MapCoordF(5, 5));
	QCOMPARE(coordinate_count(), initial_count + 1);
	QCOMPARE(tool->pendingNodeAction(), EditPointTool::PendingNodeAction::InsertNode);
	QVERIFY(status_text().contains(QStringLiteral("insert a node")));
	
	// Esc cancels the mode but keeps the selection.
	QVERIFY(press_escape());
	QCOMPARE(tool->pendingNodeAction(), EditPointTool::PendingNodeAction::None);
	QCOMPARE(map.map->getNumSelectedObjects(), 1);
	QCOMPARE(editor.editor->getTool()->toolType(), MapEditorTool::EditPoint);
	QVERIFY(!status_text().contains(QStringLiteral("insert a node")));
	
	// A second Esc clears the selection as before.
	QVERIFY(press_escape());
	QCOMPARE(map.map->getNumSelectedObjects(), 0);
	
	// Delete node: deletes the clicked node and supports undo/redo.
	auto* current_line = map.map->getCurrentPart()->getObject(0)->asPath();
	QVERIFY(current_line);
	map.map->addObjectToSelection(current_line, true);
	QVERIFY(delete_node_button->isEnabled());
	const auto count_before_delete = current_line->getCoordinateCount();
	delete_node_button->click();
	QCOMPARE(tool->pendingNodeAction(), EditPointTool::PendingNodeAction::DeleteNode);
	QVERIFY(status_text().contains(QStringLiteral("delete it")));
	click_map(MapCoordF(15, 10));
	QCOMPARE(coordinate_count(), count_before_delete - 1);
	QVERIFY(!has_coordinate_near(selected_path(), 15.0, 10.0));
	QCOMPARE(tool->pendingNodeAction(), EditPointTool::PendingNodeAction::None);
	QCOMPARE(map.map->getNumSelectedObjects(), 1);
	map.map->undoManager().undo();
	QCOMPARE(coordinate_count(), count_before_delete);
	QVERIFY(has_coordinate_near(selected_path(), 15.0, 10.0));
	map.map->undoManager().redo();
	QCOMPARE(coordinate_count(), count_before_delete - 1);
	
	// A multi-part object: deleting a node in a small part is refused.
	auto* multipart = new PathObject(map.line_symbol);
	multipart->addCoordinate(MapCoord(10, 22));
	multipart->addCoordinate(MapCoord(15, 22));
	multipart->addCoordinate(MapCoord(20, 22));
	multipart->addCoordinate(MapCoord(25.0, 22.0, MapCoord::HolePoint));
	multipart->addCoordinate(MapCoord(10, 27), true);
	multipart->addCoordinate(MapCoord(25, 27));
	map.map->addObject(multipart);
	map.map->clearObjectSelection(true);
	map.map->addObjectToSelection(multipart, true);
	QCOMPARE(multipart->parts().size(), PathPartVector::size_type(2));
	QVERIFY(delete_node_button->isEnabled());
	const auto multipart_count = multipart->getCoordinateCount();
	delete_node_button->click();
	QCOMPARE(tool->pendingNodeAction(), EditPointTool::PendingNodeAction::DeleteNode);
	click_map(MapCoordF(10, 27));
	QCOMPARE(multipart->getCoordinateCount(), multipart_count);
	QCOMPARE(tool->pendingNodeAction(), EditPointTool::PendingNodeAction::DeleteNode);
	QVERIFY(status_text().contains(QStringLiteral("part is too small")));
	QCOMPARE(map.map->getNumSelectedObjects(), 1);
	QVERIFY(press_escape());
	QCOMPARE(tool->pendingNodeAction(), EditPointTool::PendingNodeAction::None);
	
	// Deleting a node in the other part leaves that part untouched.
	delete_node_button->click();
	click_map(MapCoordF(15, 22));
	QCOMPARE(multipart->getCoordinateCount(), multipart_count - 1);
	QCOMPARE(multipart->parts().size(), PathPartVector::size_type(2));
	QCOMPARE(multipart->parts().back().size(), VirtualPath::size_type(2));
	QCOMPARE(tool->pendingNodeAction(), EditPointTool::PendingNodeAction::None);
	QCOMPARE(map.map->getNumSelectedObjects(), 1);
	
	// A closed area.
	auto* area_symbol = new AreaSymbol();
	map.map->addSymbol(area_symbol, 1);
	auto* area = new PathObject(area_symbol);
	area->addCoordinate(MapCoord(20, 10));
	area->addCoordinate(MapCoord(30, 10));
	area->addCoordinate(MapCoord(30, 20));
	area->addCoordinate(MapCoord(20, 20));
	area->addCoordinate(MapCoord(20.0, 10.0, MapCoord::ClosePoint));
	map.map->addObject(area);
	map.map->clearObjectSelection(true);
	map.map->addObjectToSelection(area, true);
	QVERIFY(add_node_button->isEnabled());
	QVERIFY(delete_node_button->isEnabled());
	const auto area_count = area->getCoordinateCount();
	delete_node_button->click();
	click_map(MapCoordF(30, 10));
	QCOMPARE(area->getCoordinateCount(), area_count - 1);
	QVERIFY(area->parts().front().isClosed());
	add_node_button->click();
	click_map(MapCoordF(25, 20));
	QCOMPARE(area->getCoordinateCount(), area_count);
	QVERIFY(area->parts().front().isClosed());
	QCOMPARE(tool->pendingNodeAction(), EditPointTool::PendingNodeAction::None);
	
	// Ctrl+click in the edit objects tool works as before.
	auto* ctrl_line = new PathObject(map.line_symbol);
	ctrl_line->addCoordinate(MapCoord(5, 20));
	ctrl_line->addCoordinate(MapCoord(15, 20));
	ctrl_line->addCoordinate(MapCoord(15, 30));
	map.map->addObject(ctrl_line);
	map.map->clearObjectSelection(true);
	editor.editor->setEditTool();
	map.map->addObjectToSelection(ctrl_line, true);
	const auto ctrl_count = ctrl_line->getCoordinateCount();
	QTest::mouseClick(editor.map_widget, Qt::LeftButton, Qt::ControlModifier,
	                  editor.map_widget->mapToViewport(MapCoordF(10, 20)).toPoint());
	QCOMPARE(ctrl_line->getCoordinateCount(), ctrl_count + 1);
	QTest::mouseClick(editor.map_widget, Qt::LeftButton, Qt::ControlModifier,
	                  editor.map_widget->mapToViewport(MapCoordF(5, 20)).toPoint());
	QCOMPARE(ctrl_line->getCoordinateCount(), ctrl_count);
	
	editor.editor->setTool(nullptr);
}



void ToolsTest::objectPropertiesBorderButtonState()
{
	TestMap map;
	ObjectPropertiesWidget widget(map.map);
	
	auto* border_button = widget.findChild<QPushButton*>(QStringLiteral("objectPropertiesBorderButton"));
	QVERIFY(border_button);
	QCOMPARE(border_button->text(), QStringLiteral("Add/remove border"));
	QVERIFY(!border_button->isHidden());
	QVERIFY(!border_button->isEnabled());
	
	map.map->addObjectToSelection(map.line_object, true);
	QVERIFY(!border_button->isEnabled());
	map.map->clearObjectSelection(true);
	
	auto* area_symbol = new AreaSymbol();
	area_symbol->setColor(map.map->getColor(0));
	map.map->addSymbol(area_symbol, map.map->getNumSymbols());
	auto* area = new PathObject(area_symbol);
	area->addCoordinate(MapCoord(40, 10));
	area->addCoordinate(MapCoord(50, 10));
	area->addCoordinate(MapCoord(50, 20));
	area->addCoordinate(MapCoord(40, 20));
	area->addCoordinate(MapCoord(40.0, 10.0, MapCoord::ClosePoint));
	map.map->addObject(area);
	map.map->addObjectToSelection(area, true);
	QVERIFY(border_button->isEnabled());
	
	map.map->addObjectToSelection(map.line_object, true);
	QCOMPARE(map.map->getNumSelectedObjects(), 2);
	QVERIFY(!border_button->isEnabled());
	map.map->clearObjectSelection(true);
	
	auto* point_symbol = new PointSymbol();
	map.map->addSymbol(point_symbol, map.map->getNumSymbols());
	auto* point_object = new PointObject(point_symbol);
	point_object->setPosition(MapCoord(0, 0));
	map.map->addObject(point_object);
	map.map->addObjectToSelection(point_object, true);
	QVERIFY(!border_button->isEnabled());
	map.map->clearObjectSelection(true);
	
	auto* text_symbol = new TextSymbol();
	map.map->addSymbol(text_symbol, map.map->getNumSymbols());
	auto* text_object = new TextObject(text_symbol);
	text_object->setText(QStringLiteral("Text"));
	map.map->addObject(text_object);
	map.map->addObjectToSelection(text_object, true);
	QVERIFY(!border_button->isEnabled());
	map.map->clearObjectSelection(true);
	
	auto* fill_symbol = new AreaSymbol();
	fill_symbol->setColor(map.map->getColor(0));
	map.map->addSymbol(fill_symbol, map.map->getNumSymbols());
	auto* outline_symbol = new LineSymbol();
	outline_symbol->setLineWidth(1);
	outline_symbol->setColor(map.map->getColor(0));
	map.map->addSymbol(outline_symbol, map.map->getNumSymbols());
	auto* combined_symbol = new CombinedSymbol();
	combined_symbol->setNumParts(2);
	combined_symbol->setPart(0, fill_symbol, false);
	combined_symbol->setPart(1, outline_symbol, false);
	map.map->addSymbol(combined_symbol, map.map->getNumSymbols());
	auto* combined_area = new PathObject(combined_symbol);
	combined_area->addCoordinate(MapCoord(60, 10));
	combined_area->addCoordinate(MapCoord(70, 10));
	combined_area->addCoordinate(MapCoord(70, 20));
	combined_area->addCoordinate(MapCoord(60, 20));
	combined_area->addCoordinate(MapCoord(60.0, 10.0, MapCoord::ClosePoint));
	map.map->addObject(combined_area);
	map.map->addObjectToSelection(combined_area, true);
	QVERIFY(border_button->isEnabled());
	map.map->clearObjectSelection(true);
}

void ToolsTest::objectPropertiesBorderToggle()
{
	TestMap map;
	map.map->setScaleDenominator(4000);
	TestMapEditor editor(map.map);
	editor.window->show();
	QTest::qWait(50);
	
	auto* view = editor.map_widget->getMapView();
	view->setZoom(4.0);
	view->setCenter(MapCoord(45, 15));
	
	editor.editor->showObjectPropertiesWindow(true);
	auto* dock = editor.window->findChild<QDockWidget*>(QStringLiteral("Object properties dock widget"));
	QVERIFY(dock);
	auto* properties_widget = dock->findChild<ObjectPropertiesWidget*>();
	QVERIFY(properties_widget);
	auto* border_button = properties_widget->findChild<QPushButton*>(QStringLiteral("objectPropertiesBorderButton"));
	QVERIFY(border_button);
	
	auto status_text = [&editor]() {
		QStringList texts;
		for (auto* label : editor.window->statusBar()->findChildren<QLabel*>())
			texts.append(label->text());
		return texts.join(QLatin1Char('\n'));
	};
	auto click_map = [&editor](const MapCoordF& pos) {
		const auto viewport_pos = editor.map_widget->mapToViewport(pos);
		editor.simulateClick(viewport_pos);
		QMouseEvent move(QEvent::MouseMove, viewport_pos.toPoint(), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
		QApplication::sendEvent(editor.map_widget, &move);
	};
	auto press_escape = [&editor]() {
		QKeyEvent press(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
		return editor.map_widget->keyPressEventFilter(&press);
	};
	auto object_count = [&map]() {
		return map.map->getCurrentPart()->getNumObjects();
	};
	auto find_new_line_object = [&map](const Object* first_excluded, const Object* second_excluded) -> PathObject* {
		auto* part = map.map->getCurrentPart();
		for (int i = 0; i < part->getNumObjects(); ++i)
		{
			auto* object = part->getObject(i);
			if (object == first_excluded || object == second_excluded || object->getType() != Object::Path)
				continue;
			return object->asPath();
		}
		return nullptr;
	};
	
	auto* area_symbol = new AreaSymbol();
	area_symbol->setColor(map.map->getColor(0));
	map.map->addSymbol(area_symbol, map.map->getNumSymbols());
	auto* area = new PathObject(area_symbol);
	area->addCoordinate(MapCoord(40, 10));
	area->addCoordinate(MapCoord(50, 10));
	area->addCoordinate(MapCoord(50, 20));
	area->addCoordinate(MapCoord(40, 20));
	area->addCoordinate(MapCoord(40.0, 10.0, MapCoord::ClosePoint));
	map.map->addObject(area);
	map.map->clearObjectSelection(true);
	map.map->addObjectToSelection(area, true);
	QVERIFY(border_button->isEnabled());
	editor.editor->getSymbolWidget()->selectSingleSymbol(map.line_symbol);
	
	const auto base_objects = object_count();
	const auto base_undo = map.map->undoManager().undoStepCount();
	
	// (a) Plain area symbol: clicking an edge adds a line object along the edge.
	border_button->click();
	auto* line_tool = qobject_cast<EditLineTool*>(editor.editor->getTool());
	QVERIFY(line_tool);
	QCOMPARE(line_tool->toolType(), MapEditorTool::EditLine);
	QVERIFY(line_tool->isBorderToggleActive());
	QVERIFY(status_text().contains(QStringLiteral("add or remove the border")));
	
	click_map(MapCoordF(45, 10));
	QCOMPARE(object_count(), base_objects + 1);
	QCOMPARE(map.map->getNumSelectedObjects(), 1);
	QCOMPARE(map.map->getFirstSelectedObject(), area);
	QVERIFY(line_tool->isBorderToggleActive());
	QCOMPARE(map.map->undoManager().undoStepCount(), base_undo + 1);
	auto* border_line = find_new_line_object(area, map.line_object);
	QVERIFY(border_line);
	QCOMPARE(border_line->getSymbol(), static_cast<const Symbol*>(map.line_symbol));
	QVERIFY(pathHasEndpoints(border_line, 40, 10, 50, 10));
	
	// Clicking the same edge again removes the line object.
	click_map(MapCoordF(45, 10));
	QCOMPARE(object_count(), base_objects);
	QCOMPARE(map.map->getNumSelectedObjects(), 1);
	QCOMPARE(map.map->getFirstSelectedObject(), area);
	QVERIFY(line_tool->isBorderToggleActive());
	QCOMPARE(map.map->undoManager().undoStepCount(), base_undo + 2);
	
	// Undo / redo of the removal.
	map.map->undoManager().undo();
	QCOMPARE(object_count(), base_objects + 1);
	border_line = find_new_line_object(area, map.line_object);
	QVERIFY(border_line);
	QVERIFY(pathHasEndpoints(border_line, 40, 10, 50, 10));
	map.map->undoManager().redo();
	QCOMPARE(object_count(), base_objects);
	QVERIFY(!line_tool->isBorderToggleActive());
	
	// (f) Selection change and tool change cancel the mode; the button toggles it.
	map.map->clearObjectSelection(true);
	map.map->addObjectToSelection(area, true);
	QVERIFY(!line_tool->isBorderToggleActive());
	border_button->click();
	QVERIFY(line_tool->isBorderToggleActive());
	QVERIFY(status_text().contains(QStringLiteral("add or remove the border")));
	border_button->click();
	QVERIFY(!line_tool->isBorderToggleActive());
	border_button->click();
	QVERIFY(line_tool->isBorderToggleActive());
	QVERIFY(press_escape());
	QVERIFY(!line_tool->isBorderToggleActive());
	QCOMPARE(map.map->getNumSelectedObjects(), 1);
	QCOMPARE(map.map->getFirstSelectedObject(), area);
	border_button->click();
	QVERIFY(line_tool->isBorderToggleActive());
	map.map->addObjectToSelection(map.line_object, true);
	QCOMPARE(map.map->getNumSelectedObjects(), 2);
	QVERIFY(!line_tool->isBorderToggleActive());
	map.map->clearObjectSelection(true);
	map.map->addObjectToSelection(area, true);
	border_button->click();
	QVERIFY(line_tool->isBorderToggleActive());
	editor.editor->setEditTool();
	QCOMPARE(editor.editor->getTool()->toolType(), MapEditorTool::EditPoint);
	map.map->clearObjectSelection(true);
	map.map->addObjectToSelection(area, true);
	
	// (g) No border symbol available: status message and no changes.
	editor.editor->getSymbolWidget()->selectSingleSymbol(area_symbol);
	border_button->click();
	auto* border_tool = qobject_cast<EditLineTool*>(editor.editor->getTool());
	QVERIFY(border_tool);
	QVERIFY(border_tool->isBorderToggleActive());
	const auto objects_before_missing = object_count();
	const auto undo_before_missing = map.map->undoManager().undoStepCount();
	click_map(MapCoordF(45, 10));
	QCOMPARE(object_count(), objects_before_missing);
	QCOMPARE(map.map->undoManager().undoStepCount(), undo_before_missing);
	QVERIFY(status_text().contains(QStringLiteral("No border symbol")));
	QVERIFY(border_tool->isBorderToggleActive());
	QCOMPARE(map.map->getNumSelectedObjects(), 1);
	
	editor.editor->setTool(nullptr);
}

void ToolsTest::objectPropertiesBorderCombined()
{
	TestMap map;
	map.map->setScaleDenominator(4000);
	TestMapEditor editor(map.map);
	editor.window->show();
	QTest::qWait(50);
	
	auto* view = editor.map_widget->getMapView();
	view->setZoom(3.0);
	view->setCenter(MapCoord(55, 15));
	
	editor.editor->showObjectPropertiesWindow(true);
	auto* dock = editor.window->findChild<QDockWidget*>(QStringLiteral("Object properties dock widget"));
	QVERIFY(dock);
	auto* properties_widget = dock->findChild<ObjectPropertiesWidget*>();
	QVERIFY(properties_widget);
	auto* border_button = properties_widget->findChild<QPushButton*>(QStringLiteral("objectPropertiesBorderButton"));
	QVERIFY(border_button);
	auto click_map = [&editor](const MapCoordF& pos) {
		const auto viewport_pos = editor.map_widget->mapToViewport(pos);
		editor.simulateClick(viewport_pos);
		QMouseEvent move(QEvent::MouseMove, viewport_pos.toPoint(), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
		QApplication::sendEvent(editor.map_widget, &move);
	};
	auto object_count = [&map]() {
		return map.map->getCurrentPart()->getNumObjects();
	};
	
	auto* black = map.map->getColor(0);
	auto* fill_symbol = new AreaSymbol();
	fill_symbol->setColor(black);
	map.map->addSymbol(fill_symbol, map.map->getNumSymbols());
	auto* outline_symbol = new LineSymbol();
	outline_symbol->setLineWidth(1);
	outline_symbol->setColor(black);
	map.map->addSymbol(outline_symbol, map.map->getNumSymbols());
	auto* combined_symbol = new CombinedSymbol();
	combined_symbol->setNumParts(2);
	combined_symbol->setPart(0, fill_symbol, false);
	combined_symbol->setPart(1, outline_symbol, false);
	map.map->addSymbol(combined_symbol, map.map->getNumSymbols());
	
	auto* area = new PathObject(combined_symbol);
	area->addCoordinate(MapCoord(40, 10));
	area->addCoordinate(MapCoord(50, 10));
	area->addCoordinate(MapCoord(50, 20));
	area->addCoordinate(MapCoord(40, 20));
	area->addCoordinate(MapCoord(40.0, 10.0, MapCoord::ClosePoint));
	map.map->addObject(area);
	map.map->clearObjectSelection(true);
	map.map->addObjectToSelection(area, true);
	QVERIFY(border_button->isEnabled());
	
	const auto base_objects = object_count();
	const auto base_undo = map.map->undoManager().undoStepCount();
	border_button->click();
	auto* line_tool = qobject_cast<EditLineTool*>(editor.editor->getTool());
	QVERIFY(line_tool);
	QVERIFY(line_tool->isBorderToggleActive());
	
	// (b) The first click converts the area to its fill part and creates an open line for the rest.
	click_map(MapCoordF(45, 10));
	QCOMPARE(object_count(), base_objects + 1);
	QCOMPARE(area->getSymbol(), static_cast<const Symbol*>(fill_symbol));
	QCOMPARE(map.map->getNumSelectedObjects(), 1);
	QCOMPARE(map.map->getFirstSelectedObject(), area);
	QVERIFY(line_tool->isBorderToggleActive());
	QCOMPARE(map.map->undoManager().undoStepCount(), base_undo + 1);
	PathObject* rest_line = nullptr;
	for (int i = 0; i < object_count(); ++i)
	{
		auto* object = map.map->getCurrentPart()->getObject(i);
		if (object == area || object == map.line_object)
			continue;
		rest_line = object->asPath();
	}
	QVERIFY(rest_line);
	QCOMPARE(rest_line->getSymbol(), static_cast<const Symbol*>(outline_symbol));
	QCOMPARE(rest_line->getCoordinateCount(), MapCoordVector::size_type(4));
	QVERIFY(!rest_line->parts().front().isClosed());
	QVERIFY(qAbs(rest_line->getCoordinate(0).x() - 50.0) < 0.01);
	QVERIFY(qAbs(rest_line->getCoordinate(0).y() - 10.0) < 0.01);
	QVERIFY(qAbs(rest_line->getCoordinate(1).x() - 50.0) < 0.01);
	QVERIFY(qAbs(rest_line->getCoordinate(1).y() - 20.0) < 0.01);
	QVERIFY(qAbs(rest_line->getCoordinate(2).x() - 40.0) < 0.01);
	QVERIFY(qAbs(rest_line->getCoordinate(2).y() - 20.0) < 0.01);
	QVERIFY(qAbs(rest_line->getCoordinate(3).x() - 40.0) < 0.01);
	QVERIFY(qAbs(rest_line->getCoordinate(3).y() - 10.0) < 0.01);
	
	// The clicked edge has no border now: clicking it again adds a line object.
	click_map(MapCoordF(45, 10));
	QCOMPARE(object_count(), base_objects + 2);
	QCOMPARE(area->getSymbol(), static_cast<const Symbol*>(fill_symbol));
	QCOMPARE(map.map->getNumSelectedObjects(), 1);
	QCOMPARE(map.map->getFirstSelectedObject(), area);
	QVERIFY(line_tool->isBorderToggleActive());
	QCOMPARE(map.map->undoManager().undoStepCount(), base_undo + 2);
	PathObject* edge_line = nullptr;
	for (int i = 0; i < object_count(); ++i)
	{
		auto* object = map.map->getCurrentPart()->getObject(i);
		if (object == area || object == map.line_object || object == rest_line)
			continue;
		edge_line = object->asPath();
	}
	QVERIFY(edge_line);
	QCOMPARE(edge_line->getSymbol(), static_cast<const Symbol*>(outline_symbol));
	QVERIFY(pathHasEndpoints(edge_line, 40, 10, 50, 10));
	
	// Clicking another edge removes its border from the rest contour line.
	const auto objects_before_right = object_count();
	const auto undo_before_right = map.map->undoManager().undoStepCount();
	click_map(MapCoordF(50, 15));
	QCOMPARE(object_count(), objects_before_right);
	QCOMPARE(map.map->undoManager().undoStepCount(), undo_before_right + 1);
	QCOMPARE(map.map->getNumSelectedObjects(), 1);
	QCOMPARE(map.map->getFirstSelectedObject(), area);
	QVERIFY(line_tool->isBorderToggleActive());
	bool rest_line_present = false;
	PathObject* cut_rest_line = nullptr;
	for (int i = 0; i < object_count(); ++i)
	{
		auto* object = map.map->getCurrentPart()->getObject(i);
		if (object == rest_line)
			rest_line_present = true;
		else if (object != area && object != map.line_object && object != edge_line
		         && object->getType() == Object::Path)
			cut_rest_line = object->asPath();
	}
	QVERIFY(!rest_line_present);
	QVERIFY(cut_rest_line);
	QCOMPARE(cut_rest_line->getCoordinateCount(), MapCoordVector::size_type(3));
	QVERIFY(qAbs(cut_rest_line->getCoordinate(0).x() - 50.0) < 0.01);
	QVERIFY(qAbs(cut_rest_line->getCoordinate(0).y() - 20.0) < 0.01);
	QVERIFY(qAbs(cut_rest_line->getCoordinate(1).x() - 40.0) < 0.01);
	QVERIFY(qAbs(cut_rest_line->getCoordinate(1).y() - 20.0) < 0.01);
	QVERIFY(qAbs(cut_rest_line->getCoordinate(2).x() - 40.0) < 0.01);
	QVERIFY(qAbs(cut_rest_line->getCoordinate(2).y() - 10.0) < 0.01);
	
	// (e) A multi-part area: toggling an edge of the hole preserves the other parts.
	MapCoordVector holed_coords;
	holed_coords.emplace_back(60, 10);
	holed_coords.emplace_back(70, 10);
	holed_coords.emplace_back(70, 20);
	holed_coords.emplace_back(60, 20);
	MapCoord outer_close(60.0, 10.0, MapCoord::ClosePoint);
	outer_close.setHolePoint(true);
	holed_coords.push_back(outer_close);
	holed_coords.emplace_back(63, 13);
	holed_coords.emplace_back(67, 13);
	holed_coords.emplace_back(67, 17);
	holed_coords.emplace_back(63, 17);
	holed_coords.emplace_back(MapCoord(63.0, 13.0, MapCoord::ClosePoint));
	auto* holed_area = new PathObject(combined_symbol, holed_coords);
	map.map->addObject(holed_area);
	QCOMPARE(holed_area->parts().size(), PathPartVector::size_type(2));
	map.map->clearObjectSelection(true);
	map.map->addObjectToSelection(holed_area, true);
	QVERIFY(!line_tool->isBorderToggleActive());
	border_button->click();
	QVERIFY(line_tool->isBorderToggleActive());
	const auto objects_before_hole = object_count();
	const auto undo_before_hole = map.map->undoManager().undoStepCount();
	click_map(MapCoordF(65, 13));
	QCOMPARE(object_count(), objects_before_hole + 2);
	QCOMPARE(holed_area->getSymbol(), static_cast<const Symbol*>(fill_symbol));
	QCOMPARE(map.map->getNumSelectedObjects(), 1);
	QCOMPARE(map.map->getFirstSelectedObject(), holed_area);
	QCOMPARE(map.map->undoManager().undoStepCount(), undo_before_hole + 1);
	bool found_open_hole_line = false;
	bool found_closed_outer_line = false;
	for (int i = objects_before_hole; i < object_count(); ++i)
	{
		auto* object = map.map->getCurrentPart()->getObject(i);
		if (object->getType() != Object::Path)
			continue;
		auto* path = object->asPath();
		if (path->getSymbol() != outline_symbol)
			continue;
		const auto& part = path->parts().front();
		if (!part.isClosed() && path->getCoordinateCount() == MapCoordVector::size_type(4))
			found_open_hole_line = true;
		if (part.isClosed() && path->getCoordinateCount() == MapCoordVector::size_type(5))
			found_closed_outer_line = true;
	}
	QVERIFY(found_open_hole_line);
	QVERIFY(found_closed_outer_line);
	
	// Undo / redo of the combined-symbol conversion.
	map.map->undoManager().undo();
	QCOMPARE(object_count(), objects_before_hole);
	QCOMPARE(holed_area->getSymbol(), static_cast<const Symbol*>(combined_symbol));
	QCOMPARE(map.map->getNumSelectedObjects(), 1);
	QCOMPARE(map.map->getFirstSelectedObject(), holed_area);
	map.map->undoManager().redo();
	QCOMPARE(object_count(), objects_before_hole + 2);
	QCOMPARE(holed_area->getSymbol(), static_cast<const Symbol*>(fill_symbol));
	
	editor.editor->setTool(nullptr);
}

void ToolsTest::objectPropertiesBorderLineCoverage()
{
	TestMap map;
	map.map->setScaleDenominator(4000);
	TestMapEditor editor(map.map);
	editor.window->show();
	QTest::qWait(50);
	
	auto* view = editor.map_widget->getMapView();
	view->setZoom(4.0);
	view->setCenter(MapCoord(55, 15));
	
	editor.editor->showObjectPropertiesWindow(true);
	auto* dock = editor.window->findChild<QDockWidget*>(QStringLiteral("Object properties dock widget"));
	QVERIFY(dock);
	auto* properties_widget = dock->findChild<ObjectPropertiesWidget*>();
	QVERIFY(properties_widget);
	auto* border_button = properties_widget->findChild<QPushButton*>(QStringLiteral("objectPropertiesBorderButton"));
	QVERIFY(border_button);
	auto click_map = [&editor](const MapCoordF& pos) {
		const auto viewport_pos = editor.map_widget->mapToViewport(pos);
		editor.simulateClick(viewport_pos);
		QMouseEvent move(QEvent::MouseMove, viewport_pos.toPoint(), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
		QApplication::sendEvent(editor.map_widget, &move);
	};
	auto object_count = [&map]() {
		return map.map->getCurrentPart()->getNumObjects();
	};
	auto find_imported_lines = [&map](const Symbol* imported_symbol) {
		std::vector<PathObject*> result;
		auto* part = map.map->getCurrentPart();
		for (int i = 0; i < part->getNumObjects(); ++i)
		{
			auto* object = part->getObject(i);
			if (object != map.line_object && object->getType() == Object::Path
			    && object->asPath()->getSymbol() == imported_symbol)
				result.push_back(object->asPath());
		}
		return result;
	};
	
	auto* area_symbol = new AreaSymbol();
	area_symbol->setColor(map.map->getColor(0));
	map.map->addSymbol(area_symbol, map.map->getNumSymbols());
	auto* imported_symbol = new LineSymbol();
	imported_symbol->setLineWidth(1);
	imported_symbol->setColor(map.map->getColor(0));
	map.map->addSymbol(imported_symbol, map.map->getNumSymbols());
	
	auto* area = new PathObject(area_symbol);
	area->addCoordinate(MapCoord(40, 10));
	area->addCoordinate(MapCoord(50, 10));
	area->addCoordinate(MapCoord(50, 20));
	area->addCoordinate(MapCoord(40, 20));
	area->addCoordinate(MapCoord(40.0, 10.0, MapCoord::ClosePoint));
	map.map->addObject(area);
	
	// (c) An imported line extends beyond the edge; its nodes do not match the area nodes.
	auto* imported_line = new PathObject(imported_symbol);
	imported_line->addCoordinate(MapCoord(35, 10));
	imported_line->addCoordinate(MapCoord(55, 10));
	map.map->addObject(imported_line);
	
	map.map->clearObjectSelection(true);
	map.map->addObjectToSelection(area, true);
	border_button->click();
	auto* line_tool = qobject_cast<EditLineTool*>(editor.editor->getTool());
	QVERIFY(line_tool);
	QVERIFY(line_tool->isBorderToggleActive());
	const auto base_objects = object_count();
	const auto base_undo = map.map->undoManager().undoStepCount();
	
	click_map(MapCoordF(45, 10));
	QCOMPARE(object_count(), base_objects + 1);
	QCOMPARE(area->getSymbol(), static_cast<const Symbol*>(area_symbol));
	QCOMPARE(map.map->getNumSelectedObjects(), 1);
	QCOMPARE(map.map->getFirstSelectedObject(), area);
	QVERIFY(line_tool->isBorderToggleActive());
	QCOMPARE(map.map->undoManager().undoStepCount(), base_undo + 1);
	auto pieces = find_imported_lines(imported_symbol);
	QCOMPARE(pieces.size(), std::size_t(2));
	const bool before_first = pathHasEndpoints(pieces[0], 35, 10, 40, 10);
	const bool after_first = pathHasEndpoints(pieces[0], 50, 10, 55, 10);
	const bool before_second = pathHasEndpoints(pieces[1], 35, 10, 40, 10);
	const bool after_second = pathHasEndpoints(pieces[1], 50, 10, 55, 10);
	QVERIFY((before_first && after_second) || (after_first && before_second));
	
	map.map->undoManager().undo();
	QCOMPARE(object_count(), base_objects);
	pieces = find_imported_lines(imported_symbol);
	QCOMPARE(pieces.size(), std::size_t(1));
	QVERIFY(pathHasEndpoints(pieces[0], 35, 10, 55, 10));
	
	// A line object which is exactly the edge is deleted.
	auto* second_area = new PathObject(area_symbol);
	second_area->addCoordinate(MapCoord(60, 10));
	second_area->addCoordinate(MapCoord(70, 10));
	second_area->addCoordinate(MapCoord(70, 20));
	second_area->addCoordinate(MapCoord(60, 20));
	second_area->addCoordinate(MapCoord(60.0, 10.0, MapCoord::ClosePoint));
	map.map->addObject(second_area);
	auto* exact_line = new PathObject(imported_symbol);
	exact_line->addCoordinate(MapCoord(60, 10));
	exact_line->addCoordinate(MapCoord(70, 10));
	map.map->addObject(exact_line);
	map.map->clearObjectSelection(true);
	map.map->addObjectToSelection(second_area, true);
	editor.editor->setTool(nullptr); // ensure the next border button click creates a fresh tool
	border_button->click();
	auto* tool = qobject_cast<EditLineTool*>(editor.editor->getTool());
	QVERIFY(tool);
	QVERIFY(tool->isBorderToggleActive());
	const auto objects_before_exact = object_count();
	const auto undo_before_exact = map.map->undoManager().undoStepCount();
	click_map(MapCoordF(65, 10));
	QCOMPARE(object_count(), objects_before_exact - 1);
	QCOMPARE(map.map->getNumSelectedObjects(), 1);
	QCOMPARE(map.map->getFirstSelectedObject(), second_area);
	QCOMPARE(map.map->undoManager().undoStepCount(), undo_before_exact + 1);
	bool exact_line_present = false;
	for (int i = 0; i < object_count(); ++i)
	{
		if (map.map->getCurrentPart()->getObject(i) == exact_line)
			exact_line_present = true;
	}
	QVERIFY(!exact_line_present);
	
	editor.editor->setTool(nullptr);
}

void ToolsTest::objectPropertiesBorderCurve()
{
	TestMap map;
	map.map->setScaleDenominator(4000);
	TestMapEditor editor(map.map);
	editor.window->show();
	QTest::qWait(50);
	
	auto* view = editor.map_widget->getMapView();
	view->setZoom(4.0);
	view->setCenter(MapCoord(45, 12));
	
	editor.editor->showObjectPropertiesWindow(true);
	auto* dock = editor.window->findChild<QDockWidget*>(QStringLiteral("Object properties dock widget"));
	QVERIFY(dock);
	auto* properties_widget = dock->findChild<ObjectPropertiesWidget*>();
	QVERIFY(properties_widget);
	auto* border_button = properties_widget->findChild<QPushButton*>(QStringLiteral("objectPropertiesBorderButton"));
	QVERIFY(border_button);
	auto click_map = [&editor](const MapCoordF& pos) {
		const auto viewport_pos = editor.map_widget->mapToViewport(pos);
		editor.simulateClick(viewport_pos);
		QMouseEvent move(QEvent::MouseMove, viewport_pos.toPoint(), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
		QApplication::sendEvent(editor.map_widget, &move);
	};
	auto object_count = [&map]() {
		return map.map->getCurrentPart()->getNumObjects();
	};
	
	auto* area_symbol = new AreaSymbol();
	area_symbol->setColor(map.map->getColor(0));
	map.map->addSymbol(area_symbol, map.map->getNumSymbols());
	auto* area = new PathObject(area_symbol);
	MapCoord curve_start(40.0, 10.0);
	curve_start.setCurveStart(true);
	area->addCoordinate(curve_start);
	area->addCoordinate(MapCoord(42, 4));
	area->addCoordinate(MapCoord(48, 4));
	area->addCoordinate(MapCoord(50, 10));
	area->addCoordinate(MapCoord(50, 20));
	area->addCoordinate(MapCoord(40, 20));
	area->addCoordinate(MapCoord(40.0, 10.0, MapCoord::ClosePoint));
	map.map->addObject(area);
	map.map->clearObjectSelection(true);
	map.map->addObjectToSelection(area, true);
	QVERIFY(border_button->isEnabled());
	editor.editor->getSymbolWidget()->selectSingleSymbol(map.line_symbol);
	
	// (d) A curved edge: the new line object repeats the curve including the handles.
	border_button->click();
	auto* line_tool = qobject_cast<EditLineTool*>(editor.editor->getTool());
	QVERIFY(line_tool);
	QVERIFY(line_tool->isBorderToggleActive());
	const auto base_objects = object_count();
	const auto base_undo = map.map->undoManager().undoStepCount();
	
	click_map(MapCoordF(45, 5.5));
	QCOMPARE(object_count(), base_objects + 1);
	QCOMPARE(map.map->getNumSelectedObjects(), 1);
	QCOMPARE(map.map->getFirstSelectedObject(), area);
	QVERIFY(line_tool->isBorderToggleActive());
	QCOMPARE(map.map->undoManager().undoStepCount(), base_undo + 1);
	PathObject* curve_line = nullptr;
	for (int i = 0; i < object_count(); ++i)
	{
		auto* object = map.map->getCurrentPart()->getObject(i);
		if (object == area || object == map.line_object)
			continue;
		curve_line = object->asPath();
	}
	QVERIFY(curve_line);
	QCOMPARE(curve_line->getSymbol(), static_cast<const Symbol*>(map.line_symbol));
	QCOMPARE(curve_line->getCoordinateCount(), MapCoordVector::size_type(4));
	QVERIFY(curve_line->getCoordinate(0).isCurveStart());
	QVERIFY(!curve_line->getCoordinate(1).isCurveStart());
	QVERIFY(!curve_line->getCoordinate(2).isCurveStart());
	QVERIFY(!curve_line->getCoordinate(3).isCurveStart());
	QVERIFY(qAbs(curve_line->getCoordinate(0).x() - 40.0) < 0.01);
	QVERIFY(qAbs(curve_line->getCoordinate(0).y() - 10.0) < 0.01);
	QVERIFY(qAbs(curve_line->getCoordinate(1).x() - 42.0) < 0.01);
	QVERIFY(qAbs(curve_line->getCoordinate(1).y() - 4.0) < 0.01);
	QVERIFY(qAbs(curve_line->getCoordinate(2).x() - 48.0) < 0.01);
	QVERIFY(qAbs(curve_line->getCoordinate(2).y() - 4.0) < 0.01);
	QVERIFY(qAbs(curve_line->getCoordinate(3).x() - 50.0) < 0.01);
	QVERIFY(qAbs(curve_line->getCoordinate(3).y() - 10.0) < 0.01);
	
	// Clicking the same curved edge again removes the line object.
	click_map(MapCoordF(45, 5.5));
	QCOMPARE(object_count(), base_objects);
	QCOMPARE(map.map->getNumSelectedObjects(), 1);
	QVERIFY(line_tool->isBorderToggleActive());
	QCOMPARE(map.map->undoManager().undoStepCount(), base_undo + 2);
	
	editor.editor->setTool(nullptr);
}


void ToolsTest::measureTool()
{
	TestMap map;
	map.map->setScaleDenominator(10000);
	TestMapEditor editor(map.map);
	auto* tool = new MeasureTool(editor.editor, nullptr);
	editor.editor->setTool(tool);
	auto* widget = editor.map_widget;
	
	QPoint const start = widget->mapToViewport(MapCoord(10, 10)).toPoint();
	QPoint const end = widget->mapToViewport(MapCoord(40, 10)).toPoint();
	QVERIFY(start != end);
	QVERIFY(!tool->hasMeasurement());
	
	// Drag to create a straight segment.
	editor.simulateDrag(start, end);
	QVERIFY(tool->hasMeasurement());
	auto const expected = widget->viewportToMapF(start).distanceTo(widget->viewportToMapF(end));
	QVERIFY(expected > 0.0);
	QVERIFY(qAbs(tool->measuredDistance() - expected) < 0.1);
	QVERIFY(qAbs(tool->realDistanceMeters() - expected * 10.0) < 0.5);
	
	// Drag the end handle; the length changes.
	QPoint const end2 = end + QPoint(0, -30);
	editor.simulateDrag(end, end2);
	auto const expected2 = widget->viewportToMapF(start).distanceTo(widget->viewportToMapF(end2));
	QVERIFY(qAbs(tool->measuredDistance() - expected2) < 0.2);
	QVERIFY(tool->measuredDistance() > expected);
	
	// Drag the segment body; the length stays the same.
	QPoint const mid = (start + end2) / 2;
	editor.simulateDrag(mid, mid + QPoint(15, 10));
	QVERIFY(qAbs(tool->measuredDistance() - expected2) < 0.3);
	
	// Right-click clears the measurement.
	QTest::mouseClick(widget, Qt::RightButton, Qt::NoModifier, mid + QPoint(15, 10));
	QVERIFY(!tool->hasMeasurement());
	
	// Click twice to create a segment.
	editor.simulateClick(start);
	QVERIFY(!tool->hasMeasurement());
	editor.simulateClick(end);
	QVERIFY(tool->hasMeasurement());
	QVERIFY(qAbs(tool->measuredDistance() - expected) < 0.1);
	
	// Shift+drag creates a freehand curve; its length exceeds the straight chord.
	QTest::mouseClick(widget, Qt::RightButton, Qt::NoModifier, end);
	QVERIFY(!tool->hasMeasurement());
	QPoint const bend = (start + end) / 2 + QPoint(0, -40);
	auto sendMove = [widget](const QPoint& pos) {
		QMouseEvent move(QEvent::MouseMove, pos, widget->mapToGlobal(pos), Qt::NoButton, Qt::LeftButton, Qt::ShiftModifier);
		QApplication::sendEvent(widget, &move);
	};
	QTest::mousePress(widget, Qt::LeftButton, Qt::ShiftModifier, start);
	sendMove(bend);
	sendMove(end);
	QTest::mouseRelease(widget, Qt::LeftButton, Qt::ShiftModifier, end);
	QVERIFY(tool->hasMeasurement());
	QVERIFY(tool->measuredDistance() > expected + 1.0);
	
	editor.editor->setTool(nullptr);
}

void ToolsTest::calibrationDialog()
{
	TestMap map;
	map.map->setScaleDenominator(10000);
	auto* object = map.line_object;
	
	CalibrateMapScaleDialog dialog(nullptr, map.map, 30.0);
	auto* actual_spin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("actualDistanceSpin"));
	QVERIFY(actual_spin);
	QVERIFY(qAbs(dialog.correctionFactor() - 1.0) < 1e-9);
	QVERIFY(dialog.scaleObjects());
	QVERIFY(!dialog.scaleSymbols());
	QVERIFY(!dialog.scaleTemplates());
	
	actual_spin->setValue(36.0);
	QVERIFY(qAbs(dialog.correctionFactor() - 1.2) < 1e-9);
	
	map.map->changeScale(map.map->getScaleDenominator(), dialog.correctionFactor(), MapCoord(0, 0),
	                     dialog.scaleSymbols(), dialog.scaleObjects(), dialog.adjustGeoreferencing(), dialog.scaleTemplates());
	QCOMPARE(map.map->getScaleDenominator(), 10000u);
	QVERIFY(qAbs(object->getCoordinate(0).x() - 12.0) < 0.01);
	QVERIFY(qAbs(object->getCoordinate(0).y() - 12.0) < 0.01);
	
	delete map.map;
	map.map = nullptr;
}

void ToolsTest::importObjectTool()
{
	// Synthetic underlay: a grey rectangle inside a black frame on a white
	// background, plus a tiny grey square which is too small to be imported.
	constexpr int image_width = 100;
	constexpr int image_height = 80;
	QImage image(image_width, image_height, QImage::Format_RGB32);
	image.fill(qRgb(255, 255, 255));
	{
		QPainter painter(&image);
		painter.fillRect(26, 16, 48, 48, qRgb(0, 0, 0));       // black frame: 26..73 x 16..63
		painter.fillRect(30, 20, 40, 40, qRgb(128, 128, 128)); // grey fill: 30..69 x 20..59
		painter.fillRect(33, 23, 4, 4, qRgb(255, 255, 255));   // hole in the grey fill: 33..36 x 23..26
		painter.fillRect(8, 62, 3, 3, qRgb(128, 128, 128));    // too small to import
	}
	QTemporaryDir temp_dir;
	QVERIFY(temp_dir.isValid());
	QString const image_path = temp_dir.filePath(QStringLiteral("underlay.png"));
	QVERIFY(image.save(image_path, "PNG"));
	
	auto* map = new Map();
	auto* black = new MapColor();
	black->setCmyk(MapColorCmyk(0.0f, 0.0f, 0.0f, 1.0f));
	black->setOpacity(1.0f);
	black->setName(QStringLiteral("black"));
	map->addColor(black, 0);
	auto* grey = new MapColor();
	grey->setRgb(MapColorRgb(0.5f, 0.5f, 0.5f));
	grey->setOpacity(1.0f);
	grey->setName(QStringLiteral("grey"));
	map->addColor(grey, 1);
	auto* white = new MapColor();
	white->setCmyk(MapColorCmyk(0.0f, 0.0f, 0.0f, 0.0f));
	white->setOpacity(1.0f);
	white->setName(QStringLiteral("white"));
	map->addColor(white, 2);
	
	auto* area_symbol = new AreaSymbol();
	area_symbol->setNumberComponent(0, 101);
	area_symbol->setName(QStringLiteral("Grey area"));
	area_symbol->setColor(grey);
	map->addSymbol(area_symbol, 0);
	
	auto* line_symbol = new LineSymbol();
	line_symbol->setLineWidth(1);
	line_symbol->setNumberComponent(0, 102);
	line_symbol->setName(QStringLiteral("Black line"));
	line_symbol->setColor(black);
	map->addSymbol(line_symbol, 1);
	
	auto templ = std::make_unique<TemplateImage>(image_path, map);
	QVERIFY(templ->loadTemplateFileImpl());
	auto const template_scale = 25.4 / 254.0; // 254 dpi: 0.1 mm per image pixel
	templ->setTemplateScaleX(template_scale);
	templ->setTemplateScaleY(template_scale);
	templ->setTemplateShear(0);
	templ->setTemplateRotation(0);
	templ->setTemplatePosition(MapCoord{});
	templ->setTemplateState(Template::Loaded);
	auto* templ_ptr = templ.get();
	map->addTemplate(-1, std::move(templ));
	
	TestMapEditor editor(map);
	editor.window->show();
	QTest::qWait(50);
	auto* view = editor.map_widget->getMapView();
	view->setZoom(16.0);
	view->setCenter(MapCoord(0, 0));
	view->setTemplateVisibility(templ_ptr, { 1.0f, true });
	
	// The action activates the tool together with its dock.
	editor.editor->importObjectsClicked(true);
	auto* tool = qobject_cast<ImportObjectTool*>(editor.editor->getTool());
	QVERIFY(tool);
	QCOMPARE(tool->toolType(), MapEditorTool::ImportObject);
	auto* dock = editor.window->findChild<QDockWidget*>(QStringLiteral("Import objects dock widget"));
	QVERIFY(dock);
	QVERIFY(dock->isVisible());
	auto* symbol_label = dock->findChild<QLabel*>(QStringLiteral("importObjectsSymbolLabel"));
	auto* status_label = dock->findChild<QLabel*>(QStringLiteral("importObjectsStatusLabel"));
	QVERIFY(symbol_label && status_label);
	
	// Click at an image grid position (pixel corners are at integer coordinates).
	auto const clickGrid = [&editor, templ_ptr](double gx, double gy) {
		auto const map_pos = templ_ptr->templateToMap(QPointF(gx - 0.5 * image_width, gy - 0.5 * image_height));
		editor.simulateClick(editor.map_widget->mapToViewport(QPointF(map_pos.x(), map_pos.y())));
	};
	auto const expectedExtent = [templ_ptr](double left, double top, double right, double bottom) {
		auto const tl = templ_ptr->templateToMap(QPointF(left - 0.5 * image_width, top - 0.5 * image_height));
		auto const br = templ_ptr->templateToMap(QPointF(right - 0.5 * image_width, bottom - 0.5 * image_height));
		return QRectF(QPointF(tl.x(), tl.y()), QPointF(br.x(), br.y())).normalized();
	};
	auto const extentMatches = [](const QRectF& actual, const QRectF& expected) {
		return qAbs(actual.left() - expected.left()) < 0.05
		       && qAbs(actual.top() - expected.top()) < 0.05
		       && qAbs(actual.right() - expected.right()) < 0.05
		       && qAbs(actual.bottom() - expected.bottom()) < 0.05;
	};
	
	// Without an area symbol, nothing is created.
	auto* symbol_widget = editor.editor->getSymbolWidget();
	QVERIFY(symbol_widget);
	symbol_widget->selectSingleSymbol(nullptr);
	QCoreApplication::processEvents();
	QVERIFY(!tool->targetSymbol());
	clickGrid(50.5, 40.5);
	QCOMPARE(map->getNumObjects(), 0);
	QVERIFY(!tool->lastMessage().isEmpty());
	
	// The symbol selected in the Symbol dock is used.
	symbol_widget->selectSingleSymbol(area_symbol);
	QCoreApplication::processEvents();
	QCOMPARE(static_cast<const Symbol*>(editor.editor->activeSymbol()), static_cast<const Symbol*>(area_symbol));
	QCOMPARE(tool->targetSymbol(), static_cast<const Symbol*>(area_symbol));
	QVERIFY(symbol_label->text().contains(QStringLiteral("Grey area")));
	
	// A click on the grey fill creates an area object with the grey rectangle
	// and its hole.
	clickGrid(50.5, 40.5);
	QCOMPARE(map->getNumObjects(), 1);
	auto* object = map->getCurrentPart()->getObject(0);
	QVERIFY(object);
	QCOMPARE(object->getSymbol(), static_cast<const Symbol*>(area_symbol));
	QCOMPARE(object->getTag(QStringLiteral("generator")), QStringLiteral("raster_object_import"));
	auto* path = object->asPath();
	QVERIFY(path);
	QCOMPARE(path->parts().size(), PathPartVector::size_type(2));
	QVERIFY(path->parts().front().isClosed());
	QVERIFY(path->parts().back().isClosed());
	QRectF hole_bounds;
	for (auto index = path->parts().back().first_index; index < path->parts().back().last_index; ++index)
	{
		auto const& coord = path->getCoordinate(index);
		rectIncludeSafe(hole_bounds, QPointF(coord.x(), coord.y()));
	}
	QVERIFY2(extentMatches(hole_bounds, expectedExtent(33, 23, 37, 27)),
	         qPrintable(QStringLiteral("hole %1,%2 %3x%4")
	                    .arg(hole_bounds.left())
	                    .arg(hole_bounds.top())
	                    .arg(hole_bounds.width())
	                    .arg(hole_bounds.height())));
	// The straight rectangle edges are straightened: 4 corners plus the closing
	// point for the outer boundary and for the hole.
	QVERIFY2(path->getCoordinateCount() <= 12,
	         qPrintable(QStringLiteral("coords=%1").arg(path->getCoordinateCount())));
	QVERIFY(tool->lastMessage().startsWith(QStringLiteral("Imported")));
	QVERIFY(status_label->text().startsWith(QStringLiteral("Imported")));
	QVERIFY2(extentMatches(object->getExtent(), expectedExtent(30, 20, 70, 60)),
	         qPrintable(QStringLiteral("extent %1,%2 %3x%4")
	                    .arg(object->getExtent().left())
	                    .arg(object->getExtent().top())
	                    .arg(object->getExtent().width())
	                    .arg(object->getExtent().height())));
	
	// Undo removes the object, redo adds it back.
	map->undoManager().undo();
	QCOMPARE(map->getNumObjects(), 0);
	map->undoManager().redo();
	QCOMPARE(map->getNumObjects(), 1);
	
	// Clicking the white background selects an area which is too large.
	auto const too_large_message = RasterObjectExtractor::statusMessage(RasterObjectExtractor::Status::TooLarge);
	QVERIFY(!too_large_message.isEmpty());
	clickGrid(5.5, 5.5);
	QCOMPARE(map->getNumObjects(), 1);
	QCOMPARE(tool->lastMessage(), too_large_message);
	
	// Clicking the tiny grey square: the area is too small.
	clickGrid(9.5, 63.5);
	QCOMPARE(map->getNumObjects(), 1);
	QCOMPARE(tool->lastMessage(), RasterObjectExtractor::statusMessage(RasterObjectExtractor::Status::TooSmall));
	
	// Clicking outside the image template: nothing to import.
	editor.simulateClick(editor.map_widget->mapToViewport(QPointF(30.0, 20.0)));
	QCOMPARE(map->getNumObjects(), 1);
	QCOMPARE(tool->lastMessage(), QStringLiteral("No visible underlay image at the clicked position."));
	
	// A line symbol is accepted for the line mode.
	symbol_widget->selectSingleSymbol(line_symbol);
	QCoreApplication::processEvents();
	QCOMPARE(tool->targetSymbol(), static_cast<const Symbol*>(line_symbol));
	QVERIFY(symbol_label->text().contains(QStringLiteral("Black line")));
	QVERIFY(symbol_label->text().contains(QStringLiteral("(line)")));
	
	// A symbol which is neither an area nor a line symbol is rejected.
	auto* point_symbol = new PointSymbol();
	point_symbol->setNumberComponent(0, 103);
	point_symbol->setName(QStringLiteral("Point"));
	map->addSymbol(point_symbol, 2);
	symbol_widget->selectSingleSymbol(point_symbol);
	QCoreApplication::processEvents();
	QVERIFY(!tool->targetSymbol());
	clickGrid(50.5, 40.5);
	QCOMPARE(map->getNumObjects(), 1);
	QCOMPARE(tool->lastMessage(), QStringLiteral("The symbol selected in the Symbol dock is not an area or line symbol."));
	
	symbol_widget->selectSingleSymbol(area_symbol);
	QCoreApplication::processEvents();
	QVERIFY(symbol_label->text().contains(QStringLiteral("(area)")));
	
	// A moved template: the object is created at the moved position.
	templ_ptr->setTemplatePosition(MapCoord(20, 10));
	view->setCenter(MapCoord(20, 10));
	clickGrid(50.5, 40.5);
	QCOMPARE(map->getNumObjects(), 2);
	auto* moved_object = map->getCurrentPart()->getObject(1);
	QVERIFY(moved_object);
	QCOMPARE(moved_object->getSymbol(), static_cast<const Symbol*>(area_symbol));
	QVERIFY2(extentMatches(moved_object->getExtent(), expectedExtent(30, 20, 70, 60)),
	         qPrintable(QStringLiteral("extent %1,%2 %3x%4")
	                    .arg(moved_object->getExtent().left())
	                    .arg(moved_object->getExtent().top())
	                    .arg(moved_object->getExtent().width())
	                    .arg(moved_object->getExtent().height())));
	
	// The old template position is no longer covered.
	editor.simulateClick(editor.map_widget->mapToViewport(QPointF(-4.0, -3.0)));
	QCOMPARE(map->getNumObjects(), 2);
	QCOMPARE(tool->lastMessage(), QStringLiteral("No visible underlay image at the clicked position."));
	
	// A rotated template: the object follows the rotation.
	templ_ptr->setTemplateRotation(qDegreesToRadians(90.0));
	auto const corners = [templ_ptr](double left, double top, double right, double bottom) {
		QRectF bounds;
		for (auto const& corner : { QPointF(left, top), QPointF(right, top), QPointF(right, bottom), QPointF(left, bottom) })
		{
			auto const map_pos = templ_ptr->templateToMap(
			    QPointF(corner.x() - 0.5 * image_width, corner.y() - 0.5 * image_height));
			rectIncludeSafe(bounds, QPointF(map_pos.x(), map_pos.y()));
		}
		return bounds;
	};
	view->setCenter(MapCoord(20, 10));
	clickGrid(50.5, 40.5);
	QCOMPARE(map->getNumObjects(), 3);
	auto* rotated_object = map->getCurrentPart()->getObject(2);
	QVERIFY(rotated_object);
	QCOMPARE(rotated_object->getSymbol(), static_cast<const Symbol*>(area_symbol));
	QVERIFY2(extentMatches(rotated_object->getExtent(), corners(30, 20, 70, 60)),
	         qPrintable(QStringLiteral("extent %1,%2 %3x%4")
	                    .arg(rotated_object->getExtent().left())
	                    .arg(rotated_object->getExtent().top())
	                    .arg(rotated_object->getExtent().width())
	                    .arg(rotated_object->getExtent().height())));
	
	// A region larger than 2048 pixels in both directions is imported as well,
	// and its long straight edges are straightened.
	constexpr int wide_width = 3000;
	constexpr int wide_height = 200;
	QImage wide_image(wide_width, wide_height, QImage::Format_RGB32);
	wide_image.fill(qRgb(255, 255, 255));
	{
		QPainter painter(&wide_image);
		painter.fillRect(50, 60, 2900, 80, qRgb(128, 128, 128));
	}
	QString const wide_image_path = temp_dir.filePath(QStringLiteral("wide.png"));
	QVERIFY(wide_image.save(wide_image_path, "PNG"));
	auto wide_templ = std::make_unique<TemplateImage>(wide_image_path, map);
	QVERIFY(wide_templ->loadTemplateFileImpl());
	wide_templ->setTemplateScaleX(template_scale);
	wide_templ->setTemplateScaleY(template_scale);
	wide_templ->setTemplateShear(0);
	wide_templ->setTemplateRotation(0);
	wide_templ->setTemplatePosition(MapCoord(0, 60));
	wide_templ->setTemplateState(Template::Loaded);
	auto* wide_templ_ptr = wide_templ.get();
	map->addTemplate(-1, std::move(wide_templ));
	view->setCenter(MapCoord(0, 60));
	QCoreApplication::processEvents();
	auto const wide_click = wide_templ_ptr->templateToMap(
	    QPointF(1500.5 - 0.5 * wide_width, 100.5 - 0.5 * wide_height));
	editor.simulateClick(editor.map_widget->mapToViewport(QPointF(wide_click.x(), wide_click.y())));
	QCOMPARE(map->getNumObjects(), 4);
	auto* wide_object = map->getCurrentPart()->getObject(3);
	QVERIFY(wide_object);
	QCOMPARE(wide_object->getSymbol(), static_cast<const Symbol*>(area_symbol));
	auto* wide_path = wide_object->asPath();
	QVERIFY(wide_path);
	QVERIFY2(wide_path->getCoordinateCount() <= 8,
	         qPrintable(QStringLiteral("coords=%1").arg(wide_path->getCoordinateCount())));
	QRectF const expected_wide(QPointF(-145.0, 56.0), QPointF(145.0, 64.0));
	QVERIFY2(extentMatches(wide_object->getExtent(), expected_wide),
	         qPrintable(QStringLiteral("extent %1,%2 %3x%4")
	                    .arg(wide_object->getExtent().left())
	                    .arg(wide_object->getExtent().top())
	                    .arg(wide_object->getExtent().width())
	                    .arg(wide_object->getExtent().height())));
	QVERIFY(tool->lastMessage().startsWith(QStringLiteral("Imported")));
	
	editor.editor->setTool(nullptr);
}

void ToolsTest::importObjectColorTolerance()
{
	// Two adjacent areas of similar colors, both close to the same color of the
	// symbol set (like light and heavy traffic pavement in a raster which uses
	// another color profile than the symbol set), and an area of a color which
	// does not match any color of the symbol set.
	constexpr int image_width = 120;
	constexpr int image_height = 90;
	QImage image(image_width, image_height, QImage::Format_RGB32);
	image.fill(qRgb(0, 100, 200));
	{
		QPainter painter(&image);
		painter.fillRect(10, 10, 50, 40, qRgb(240, 216, 201)); // left: 10..59 x 10..49
		painter.fillRect(60, 10, 50, 40, qRgb(231, 189, 157)); // right: 60..109 x 10..49
		painter.fillRect(10, 60, 50, 25, qRgb(128, 0, 128));   // bottom: 10..59 x 60..84
	}
	QTemporaryDir temp_dir;
	QVERIFY(temp_dir.isValid());
	QString const image_path = temp_dir.filePath(QStringLiteral("close_colors.png"));
	QVERIFY(image.save(image_path, "PNG"));
	
	auto* map = new Map();
	auto* light_color = new MapColor();
	light_color->setRgb(MapColorRgb(QColor(244, 213, 180)));
	light_color->setOpacity(1.0f);
	light_color->setName(QStringLiteral("Paved area, light traffic"));
	map->addColor(light_color, 0);
	auto* heavy_color = new MapColor();
	heavy_color->setRgb(MapColorRgb(QColor(234, 185, 131)));
	heavy_color->setOpacity(1.0f);
	heavy_color->setName(QStringLiteral("Paved area, heavy traffic"));
	map->addColor(heavy_color, 1);
	auto* white_color = new MapColor();
	white_color->setCmyk(MapColorCmyk(0.0f, 0.0f, 0.0f, 0.0f));
	white_color->setOpacity(1.0f);
	white_color->setName(QStringLiteral("white"));
	map->addColor(white_color, 2);
	
	auto* light_symbol = new AreaSymbol();
	light_symbol->setNumberComponent(0, 501);
	light_symbol->setName(QStringLiteral("Paved area, light traffic"));
	light_symbol->setColor(light_color);
	map->addSymbol(light_symbol, 0);
	
	auto* heavy_symbol = new AreaSymbol();
	heavy_symbol->setNumberComponent(0, 502);
	heavy_symbol->setName(QStringLiteral("Paved area, heavy traffic"));
	heavy_symbol->setColor(heavy_color);
	map->addSymbol(heavy_symbol, 1);
	
	auto templ = std::make_unique<TemplateImage>(image_path, map);
	QVERIFY(templ->loadTemplateFileImpl());
	auto const template_scale = 25.4 / 254.0; // 0.1 mm per image pixel
	templ->setTemplateScaleX(template_scale);
	templ->setTemplateScaleY(template_scale);
	templ->setTemplateShear(0);
	templ->setTemplateRotation(0);
	templ->setTemplatePosition(MapCoord{});
	templ->setTemplateState(Template::Loaded);
	auto* templ_ptr = templ.get();
	map->addTemplate(-1, std::move(templ));
	
	TestMapEditor editor(map);
	editor.window->show();
	QTest::qWait(50);
	auto* view = editor.map_widget->getMapView();
	view->setZoom(16.0);
	view->setCenter(MapCoord(0, 0));
	view->setTemplateVisibility(templ_ptr, { 1.0f, true });
	
	editor.editor->importObjectsClicked(true);
	auto* tool = qobject_cast<ImportObjectTool*>(editor.editor->getTool());
	QVERIFY(tool);
	auto* dock = editor.window->findChild<QDockWidget*>(QStringLiteral("Import objects dock widget"));
	QVERIFY(dock);
	auto* tolerance_spin = dock->findChild<QDoubleSpinBox*>(QStringLiteral("importObjectsToleranceSpin"));
	QVERIFY(tolerance_spin);
	QCOMPARE(tolerance_spin->value(), 0.0);
	QCOMPARE(tolerance_spin->specialValueText(), QStringLiteral("Auto"));
	QCOMPARE(tool->colorTolerance(), 0.0);
	
	auto* symbol_widget = editor.editor->getSymbolWidget();
	QVERIFY(symbol_widget);
	symbol_widget->selectSingleSymbol(light_symbol);
	QCoreApplication::processEvents();
	
	auto const clickGrid = [&editor, templ_ptr](double gx, double gy) {
		auto const map_pos = templ_ptr->templateToMap(QPointF(gx - 0.5 * image_width, gy - 0.5 * image_height));
		editor.simulateClick(editor.map_widget->mapToViewport(QPointF(map_pos.x(), map_pos.y())));
	};
	auto const expectedExtent = [templ_ptr](double left, double top, double right, double bottom) {
		auto const tl = templ_ptr->templateToMap(QPointF(left - 0.5 * image_width, top - 0.5 * image_height));
		auto const br = templ_ptr->templateToMap(QPointF(right - 0.5 * image_width, bottom - 0.5 * image_height));
		return QRectF(QPointF(tl.x(), tl.y()), QPointF(br.x(), br.y())).normalized();
	};
	auto const extentMatches = [](const QRectF& actual, const QRectF& expected) {
		return qAbs(actual.left() - expected.left()) < 0.05
		       && qAbs(actual.top() - expected.top()) < 0.05
		       && qAbs(actual.right() - expected.right()) < 0.05
		       && qAbs(actual.bottom() - expected.bottom()) < 0.05;
	};
	auto const extentText = [](const QRectF& rect) {
		return QStringLiteral("extent %1,%2 %3x%4").arg(rect.left()).arg(rect.top()).arg(rect.width()).arg(rect.height());
	};
	
	// Clicking the left area selects only the left area, although the colors of
	// both areas are nearest to the same color of the symbol set.
	clickGrid(35.5, 30.5);
	QCOMPARE(map->getNumObjects(), 1);
	auto* left_object = map->getCurrentPart()->getObject(0);
	QVERIFY(left_object);
	QVERIFY2(extentMatches(left_object->getExtent(), expectedExtent(10, 10, 60, 50)),
	         qPrintable(extentText(left_object->getExtent())));
	QVERIFY(tool->lastMessage().contains(QStringLiteral("color tolerance")));
	map->undoManager().undo();
	QCOMPARE(map->getNumObjects(), 0);
	
	// Clicking the right area selects only the right area.
	clickGrid(85.5, 30.5);
	QCOMPARE(map->getNumObjects(), 1);
	auto* right_object = map->getCurrentPart()->getObject(0);
	QVERIFY(right_object);
	QVERIFY2(extentMatches(right_object->getExtent(), expectedExtent(60, 10, 110, 50)),
	         qPrintable(extentText(right_object->getExtent())));
	map->undoManager().undo();
	QCOMPARE(map->getNumObjects(), 0);
	
	// A larger manual tolerance in the dock merges the two similar areas.
	tolerance_spin->setValue(20.0);
	QCOMPARE(tool->colorTolerance(), 20.0);
	clickGrid(35.5, 30.5);
	QCOMPARE(map->getNumObjects(), 1);
	auto* merged_object = map->getCurrentPart()->getObject(0);
	QVERIFY(merged_object);
	QVERIFY2(extentMatches(merged_object->getExtent(), expectedExtent(10, 10, 110, 50)),
	         qPrintable(extentText(merged_object->getExtent())));
	map->undoManager().undo();
	QCOMPARE(map->getNumObjects(), 0);
	
	// Back to the automatic tolerance: the areas are kept apart again.
	tolerance_spin->setValue(0.0);
	QCOMPARE(tool->colorTolerance(), 0.0);
	clickGrid(85.5, 30.5);
	QCOMPARE(map->getNumObjects(), 1);
	auto* right_object_again = map->getCurrentPart()->getObject(0);
	QVERIFY(right_object_again);
	QVERIFY2(extentMatches(right_object_again->getExtent(), expectedExtent(60, 10, 110, 50)),
	         qPrintable(extentText(right_object_again->getExtent())));
	map->undoManager().undo();
	QCOMPARE(map->getNumObjects(), 0);
	
	// A color which does not match any color of the symbol set can be imported too.
	clickGrid(35.5, 70.5);
	QCOMPARE(map->getNumObjects(), 1);
	auto* purple_object = map->getCurrentPart()->getObject(0);
	QVERIFY(purple_object);
	QCOMPARE(purple_object->getSymbol(), static_cast<const Symbol*>(light_symbol));
	QVERIFY2(extentMatches(purple_object->getExtent(), expectedExtent(10, 60, 60, 85)),
	         qPrintable(extentText(purple_object->getExtent())));
	
	editor.editor->setTool(nullptr);
}

void ToolsTest::importObjectLineTool()
{
	// Synthetic underlay with black strokes: a straight stroke, a T junction,
	// a closed ring, a dashed line and a tiny dot, plus a filled grey area.
	constexpr int image_width = 120;
	constexpr int image_height = 120;
	QImage image(image_width, image_height, QImage::Format_RGB32);
	image.fill(qRgb(255, 255, 255));
	auto const black = qRgb(0, 0, 0);
	{
		QPainter painter(&image);
		// Straight stroke: 10..99 x 20..22.
		painter.fillRect(10, 20, 90, 3, black);
		// T junction: 10..99 x 50..52 and 58..60 x 25..52.
		painter.fillRect(10, 50, 90, 3, black);
		painter.fillRect(58, 25, 3, 28, black);
		// Closed ring: outer 20..79 x 60..99, inner hole 26..73 x 66..93.
		painter.fillRect(20, 60, 60, 40, black);
		painter.fillRect(26, 66, 48, 28, qRgb(255, 255, 255));
		// Dashed line: 4 dashes of 15 px at y 105..107.
		for (auto const left : { 10, 33, 56, 79 })
			painter.fillRect(left, 105, 15, 3, black);
		// Filled grey area: 90..119 x 60..89.
		painter.fillRect(90, 60, 30, 30, qRgb(128, 128, 128));
		// Tiny dot: 115..116 x 105..106.
		painter.fillRect(115, 105, 2, 2, black);
	}
	QTemporaryDir temp_dir;
	QVERIFY(temp_dir.isValid());
	QString const image_path = temp_dir.filePath(QStringLiteral("line_underlay.png"));
	QVERIFY(image.save(image_path, "PNG"));
	
	auto* map = new Map();
	auto* black_color = new MapColor();
	black_color->setRgb(MapColorRgb(0.0f, 0.0f, 0.0f));
	black_color->setOpacity(1.0f);
	black_color->setName(QStringLiteral("black"));
	map->addColor(black_color, 0);
	auto* grey_color = new MapColor();
	grey_color->setRgb(MapColorRgb(0.5f, 0.5f, 0.5f));
	grey_color->setOpacity(1.0f);
	grey_color->setName(QStringLiteral("grey"));
	map->addColor(grey_color, 1);
	
	auto* area_symbol = new AreaSymbol();
	area_symbol->setNumberComponent(0, 101);
	area_symbol->setName(QStringLiteral("Grey area"));
	area_symbol->setColor(grey_color);
	map->addSymbol(area_symbol, 0);
	auto* line_symbol = new LineSymbol();
	line_symbol->setLineWidth(1.0); // 1 mm = 10 px at 0.1 mm per pixel
	line_symbol->setNumberComponent(0, 102);
	line_symbol->setName(QStringLiteral("Black line"));
	line_symbol->setColor(black_color);
	map->addSymbol(line_symbol, 1);
	auto* dashed_symbol = new LineSymbol();
	dashed_symbol->setLineWidth(0.3); // 3 px
	dashed_symbol->setNumberComponent(0, 103);
	dashed_symbol->setName(QStringLiteral("Dashed path"));
	dashed_symbol->setColor(black_color);
	dashed_symbol->setDashed(true);
	dashed_symbol->setDashLength(1500);  // 1.5 mm = 15 px
	dashed_symbol->setBreakLength(800);  // 0.8 mm = 8 px
	map->addSymbol(dashed_symbol, 2);
	
	auto templ = std::make_unique<TemplateImage>(image_path, map);
	QVERIFY(templ->loadTemplateFileImpl());
	auto const template_scale = 25.4 / 254.0; // 0.1 mm per image pixel
	templ->setTemplateScaleX(template_scale);
	templ->setTemplateScaleY(template_scale);
	templ->setTemplateShear(0);
	templ->setTemplateRotation(0);
	templ->setTemplatePosition(MapCoord{});
	templ->setTemplateState(Template::Loaded);
	auto* templ_ptr = templ.get();
	map->addTemplate(-1, std::move(templ));
	
	TestMapEditor editor(map);
	editor.window->show();
	QTest::qWait(50);
	auto* view = editor.map_widget->getMapView();
	view->setZoom(16.0);
	view->setCenter(MapCoord(0, 0));
	view->setTemplateVisibility(templ_ptr, { 1.0f, true });
	
	editor.editor->importObjectsClicked(true);
	auto* tool = qobject_cast<ImportObjectTool*>(editor.editor->getTool());
	QVERIFY(tool);
	auto* dock = editor.window->findChild<QDockWidget*>(QStringLiteral("Import objects dock widget"));
	QVERIFY(dock);
	auto* symbol_label = dock->findChild<QLabel*>(QStringLiteral("importObjectsSymbolLabel"));
	QVERIFY(symbol_label);
	auto* symbol_widget = editor.editor->getSymbolWidget();
	QVERIFY(symbol_widget);
	
	auto const clickGrid = [&editor, templ_ptr](double gx, double gy) {
		auto const map_pos = templ_ptr->templateToMap(QPointF(gx - 0.5 * image_width, gy - 0.5 * image_height));
		editor.simulateClick(editor.map_widget->mapToViewport(QPointF(map_pos.x(), map_pos.y())));
	};
	auto const gridExtent = [templ_ptr](double left, double top, double right, double bottom) {
		auto const tl = templ_ptr->templateToMap(QPointF(left - 0.5 * image_width, top - 0.5 * image_height));
		auto const br = templ_ptr->templateToMap(QPointF(right - 0.5 * image_width, bottom - 0.5 * image_height));
		return QRectF(QPointF(tl.x(), tl.y()), QPointF(br.x(), br.y())).normalized();
	};
	auto const extentMatches = [](const QRectF& actual, const QRectF& expected) {
		return qAbs(actual.left() - expected.left()) < 0.15
		       && qAbs(actual.top() - expected.top()) < 0.15
		       && qAbs(actual.right() - expected.right()) < 0.15
		       && qAbs(actual.bottom() - expected.bottom()) < 0.15;
	};
	auto const lineExtentMatches = [&extentMatches](const QRectF& actual, const QRectF& expected,
	                                                double horizontal_margin, double vertical_margin) {
		// The extent of a line object includes the half width of the line symbol.
		return extentMatches(actual, expected.adjusted(-horizontal_margin, -vertical_margin,
		                                               horizontal_margin, vertical_margin));
	};
	auto const extentText = [](const QRectF& rect) {
		return QStringLiteral("extent %1,%2 %3x%4").arg(rect.left()).arg(rect.top()).arg(rect.width()).arg(rect.height());
	};
	auto const pathOf = [map](int index) -> PathObject* {
		auto* object = map->getCurrentPart()->getObject(index);
		return object ? object->asPath() : nullptr;
	};
	
	// A straight stroke becomes one open line with its endpoints at the stroke ends.
	symbol_widget->selectSingleSymbol(line_symbol);
	QCoreApplication::processEvents();
	QVERIFY(symbol_label->text().contains(QStringLiteral("(line)")));
	clickGrid(50.5, 21.5);
	QCOMPARE(map->getNumObjects(), 1);
	auto* object = map->getCurrentPart()->getObject(0);
	QVERIFY(object);
	QCOMPARE(object->getSymbol(), static_cast<const Symbol*>(line_symbol));
	QCOMPARE(object->getTag(QStringLiteral("generator")), QStringLiteral("raster_object_import"));
	auto* path = object->asPath();
	QVERIFY(path);
	QCOMPARE(path->parts().size(), PathPartVector::size_type(1));
	QVERIFY(!path->parts().front().isClosed());
	QCOMPARE(path->getCoordinateCount(), MapCoordVector::size_type(2));
	QVERIFY2(lineExtentMatches(object->getExtent(), gridExtent(10.5, 21.5, 99.5, 21.5), 0.0, 0.5),
	         qPrintable(extentText(object->getExtent())));
	QVERIFY(tool->lastMessage().startsWith(QStringLiteral("Imported line")));
	QVERIFY(tool->lastMessage().contains(QStringLiteral("1 parts")));
	
	// Undo removes the object, redo adds it back.
	map->undoManager().undo();
	QCOMPARE(map->getNumObjects(), 0);
	map->undoManager().redo();
	QCOMPARE(map->getNumObjects(), 1);
	
	// A T junction: only the branch under the cursor is imported; it stops at
	// the junction with the other line.
	clickGrid(30.5, 51.5);
	QCOMPARE(map->getNumObjects(), 2);
	auto* junction = pathOf(1);
	QVERIFY(junction);
	QCOMPARE(junction->parts().size(), PathPartVector::size_type(1));
	QVERIFY(!junction->parts().front().isClosed());
	QCOMPARE(junction->getCoordinateCount(), MapCoordVector::size_type(2));
	QVERIFY2(lineExtentMatches(junction->getExtent(), gridExtent(10.5, 51.5, 59.5, 51.5), 0.0, 0.5),
	         qPrintable(extentText(junction->getExtent())));
	
	// A closed ring becomes one closed part.
	clickGrid(22.5, 80.5);
	QCOMPARE(map->getNumObjects(), 3);
	auto* ring = pathOf(2);
	QVERIFY(ring);
	QCOMPARE(ring->parts().size(), PathPartVector::size_type(1));
	QVERIFY(ring->parts().front().isClosed());
	QVERIFY2(ring->getCoordinateCount() <= 12,
	         qPrintable(QStringLiteral("ring coords=%1").arg(ring->getCoordinateCount())));
	QVERIFY2(lineExtentMatches(ring->getExtent(), gridExtent(23.0, 63.0, 77.0, 97.0), 0.5, 0.5),
	         qPrintable(extentText(ring->getExtent())));
	
	// A dashed line: the strokes are joined across the break length of the symbol.
	symbol_widget->selectSingleSymbol(dashed_symbol);
	QCoreApplication::processEvents();
	clickGrid(15.5, 106.5);
	QCOMPARE(map->getNumObjects(), 4);
	auto* dashed = pathOf(3);
	QVERIFY(dashed);
	QCOMPARE(dashed->getSymbol(), static_cast<const Symbol*>(dashed_symbol));
	QCOMPARE(dashed->parts().size(), PathPartVector::size_type(1));
	QVERIFY(!dashed->parts().front().isClosed());
	QCOMPARE(dashed->getCoordinateCount(), MapCoordVector::size_type(2));
	QVERIFY2(lineExtentMatches(dashed->getExtent(), gridExtent(10.5, 106.5, 93.5, 106.5), 0.0, 0.15),
	         qPrintable(extentText(dashed->getExtent())));
	
	// A click on the filled grey area is too wide for the selected line symbol.
	symbol_widget->selectSingleSymbol(line_symbol);
	QCoreApplication::processEvents();
	clickGrid(105.5, 75.5);
	QCOMPARE(map->getNumObjects(), 4);
	QCOMPARE(tool->lastMessage(), RasterObjectExtractor::statusMessage(RasterObjectExtractor::Status::TooWide));
	
	// A tiny dot is too short.
	clickGrid(115.5, 105.5);
	QCOMPARE(map->getNumObjects(), 4);
	QCOMPARE(tool->lastMessage(), RasterObjectExtractor::statusMessage(RasterObjectExtractor::Status::TooShort));
	
	// A click outside the image template: nothing to import.
	editor.simulateClick(editor.map_widget->mapToViewport(QPointF(30.0, 20.0)));
	QCOMPARE(map->getNumObjects(), 4);
	QCOMPARE(tool->lastMessage(), QStringLiteral("No visible underlay image at the clicked position."));
	
	editor.editor->setTool(nullptr);
}

void ToolsTest::paintOnTemplateFeature()
{
	// Designed for images of 100 mm at 10 pixel per mm.
	QCOMPARE(PaintOnTemplateFeature::alignmentBase(20000), 200);
	QCOMPARE(PaintOnTemplateFeature::alignmentBase(15000), 100);
	QCOMPARE(PaintOnTemplateFeature::alignmentBase(10000), 100);
	QCOMPARE(PaintOnTemplateFeature::alignmentBase(7500) , 100);
	QCOMPARE(PaintOnTemplateFeature::alignmentBase(5000) , 50);
	QCOMPARE(PaintOnTemplateFeature::alignmentBase(4000) , 50);
	QCOMPARE(PaintOnTemplateFeature::alignmentBase(1000) , 10);
	
	QCOMPARE(PaintOnTemplateFeature::roundToMultiple(-347,  10), -350);
	QCOMPARE(PaintOnTemplateFeature::roundToMultiple(-347,  20), -340);
	QCOMPARE(PaintOnTemplateFeature::roundToMultiple(-347,  50), -350);
	QCOMPARE(PaintOnTemplateFeature::roundToMultiple(-347, 100), -300);
	QCOMPARE(PaintOnTemplateFeature::roundToMultiple(347,  10), 350);
	QCOMPARE(PaintOnTemplateFeature::roundToMultiple(347,  20), 340);
	QCOMPARE(PaintOnTemplateFeature::roundToMultiple(347,  50), 350);
	QCOMPARE(PaintOnTemplateFeature::roundToMultiple(347, 100), 300);
}


void ToolsTest::testFindObjects()
{
	auto* map = new Map;
	{
		auto* normal_point_symbol = new PointSymbol();
		map->addSymbol(normal_point_symbol, 0);
		
		auto* hidden_point_symbol = new PointSymbol();
		hidden_point_symbol->setHidden(true);
		map->addSymbol(hidden_point_symbol, 1);
		
		auto* protected_point_symbol = new PointSymbol();
		protected_point_symbol->setProtected(true);
		map->addSymbol(protected_point_symbol, 2);
		
		auto add_object = [map](Symbol* symbol, const char* label) {
			auto* object = new PointObject(symbol);
			object->setTag(QLatin1String("match"), QLatin1String(label));
			map->addObject(object);
		};
		add_object(normal_point_symbol, "yes");     // expected match
		add_object(normal_point_symbol, "no");
		add_object(normal_point_symbol, "yes");     // expected match
		add_object(hidden_point_symbol, "yes");
		add_object(normal_point_symbol, "yes");     // expected match
		add_object(protected_point_symbol, "yes");
	}
	
	TestMapEditor editor(map);  // taking ownership
	
	ObjectQuery query {QLatin1String("match"), ObjectQuery::OperatorIs, QLatin1String("yes")};
	QVERIFY(query);
	
	MapFindFeature::findAllMatchingObjects(*editor.editor, query);
	QCOMPARE(map->getNumSelectedObjects(), 3);
	
	MapFindFeature::findNextMatchingObject(*editor.editor, query);
	QCOMPARE(map->getNumSelectedObjects(), 1);
	auto* first_match = map->getFirstSelectedObject();
	
	MapFindFeature::findNextMatchingObject(*editor.editor, query);
	QCOMPARE(map->getNumSelectedObjects(), 1);
	QVERIFY(map->getFirstSelectedObject() != first_match);
	
	MapFindFeature::findNextMatchingObject(*editor.editor, query);
	QCOMPARE(map->getNumSelectedObjects(), 1);
	QVERIFY(map->getFirstSelectedObject() != first_match);
	
	MapFindFeature::findNextMatchingObject(*editor.editor, query);
	QCOMPARE(map->getNumSelectedObjects(), 1);
	QVERIFY(map->getFirstSelectedObject() == first_match);
}


/*
 * We select a non-standard QPA because we don't need a real GUI window.
 */
namespace  {
	auto const Q_DECL_UNUSED qpa_selected = qputenv("QT_QPA_PLATFORM", "offscreen");  // clazy:exclude=non-pod-global-static
}


QTEST_MAIN(ToolsTest)
