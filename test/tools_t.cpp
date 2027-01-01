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

#include <Qt>
#include <QtGlobal>
#include <QtTest>
#include <QApplication>
#include <QEvent>
#include <QMetaObject>
#include <QMouseEvent>
#include <QObject>
#include <QPoint>
#include <QPointF>
#include <QString>
#include <QStringList>
#include <QWidget>

#include "core/map.h"
#include "core/map_color.h"
#include "core/map_coord.h"
#include "core/map_part.h"
#include "core/objects/object.h"
#include "core/objects/object_query.h"
#include "core/symbols/area_symbol.h"
#include "core/symbols/combined_symbol.h"
#include "core/symbols/line_symbol.h"
#include "core/symbols/point_symbol.h"
#include "global.h"
#include "gui/main_window.h"
#include "gui/map/map_editor.h"
#include "gui/map/map_find_feature.h"
#include "gui/map/map_widget.h"
#include "templates/paint_on_template_feature.h"
#include "tools/edit_line_tool.h"
#include "tools/edit_point_tool.h"
#include "tools/edit_tool.h"
#include "undo/undo_manager.h"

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


/// Records the class names of all widgets which are shown as top-level windows.
class ShownWindowsRecorder : public QObject
{
public:
	QStringList class_names;
	
	ShownWindowsRecorder() { qApp->installEventFilter(this); }
	
	bool eventFilter(QObject* watched, QEvent* event) override
	{
		if (event->type() == QEvent::Show
		    && watched->isWidgetType()
		    && static_cast<QWidget*>(watched)->isWindow())
		{
			class_names << QString::fromLatin1(watched->metaObject()->className());
		}
		return QObject::eventFilter(watched, event);
	}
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


// ### ToolsTest ###

void ToolsTest::initTestCase()
{
	Q_INIT_RESOURCE(resources);
	doStaticInitializations();
}


void ToolsTest::noExtraWindows()
{
	TestMap map;
	ShownWindowsRecorder shown_windows;
	
	// The main window itself isn't shown by TestMapEditor.
	TestMapEditor editor(map.map);
	QCOMPARE(shown_windows.class_names, QStringList{});
	
	// Verify that the recorder does work.
	editor.window->show();
	QCOMPARE(shown_windows.class_names, QStringList{QString::fromLatin1("OpenOrienteering::MainWindow")});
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



void ToolsTest::pathGaps_data()
{
	QTest::addColumn<bool>("use_line_tool");
	QTest::newRow("EditPointTool") << false;
	QTest::newRow("EditLineTool")  << true;
}

void ToolsTest::pathGaps()
{
	QFETCH(bool, use_line_tool);
	
	// Initialization
	TestMap map;
	TestMapEditor editor(map.map);
	if (use_line_tool)
		editor.editor->setTool(new EditLineTool(editor.editor, nullptr));
	else
		editor.editor->setTool(new EditPointTool(editor.editor, nullptr));
	
	const MapWidget* map_widget = editor.map_widget;
	// Undo and redo replace the object in the map.
	auto const current_object = [&map]() -> const PathObject* {
		return map.map->getCurrentPart()->getObject(0)->asPath();
	};
	auto const gap_flags_at = [current_object](MapCoordVector::size_type index) {
		return int(current_object()->getCoordinate(index).gapFlags());
	};
	auto const viewport_pos = [map_widget](double x, double y) {
		return map_widget->mapToViewport(MapCoord(x, y)).toPoint();
	};
	// Moves the cursor to the position, then clicks.
	auto const click = [&editor](const QPoint& pos, Qt::KeyboardModifiers modifiers = {}) {
		QTest::mouseMove(editor.map_widget, pos);
		QMouseEvent event(QEvent::MouseMove, pos, editor.map_widget->mapToGlobal(pos), Qt::NoButton, Qt::NoButton, modifiers);
		QApplication::sendEvent(editor.map_widget, &event);
		QTest::mouseClick(editor.map_widget, Qt::LeftButton, modifiers, pos);
	};
	auto const full_gap = int(MapCoord::MaskGapFlags);
	
	// The path has a straight segment from (10,10) to (20,10),
	// followed by a curve which passes through (25,17.5).
	auto const on_straight = viewport_pos(15, 10);
	auto const on_curve    = viewport_pos(25, 17.5);
	QCOMPARE(current_object()->getCoordinateCount(), MapCoordVector::size_type(5));
	QVERIFY(current_object()->getCoordinate(1).isCurveStart());
	
	// Click to select the object
	click(on_straight);
	QCOMPARE(map.map->getFirstSelectedObject(), map.line_object);
	QCOMPARE(gap_flags_at(0), 0);
	
	// With the space key pressed, a click on a segment hides it.
	QTest::keyPress(editor.map_widget, Qt::Key_Space);
	click(on_straight);
	QCOMPARE(current_object()->getCoordinateCount(), MapCoordVector::size_type(5));
	QCOMPARE(gap_flags_at(0), full_gap);
	QCOMPARE(gap_flags_at(1), 0);
	
	// Undo and redo
	QVERIFY(map.map->undoManager().undo());
	QCOMPARE(gap_flags_at(0), 0);
	QVERIFY(map.map->undoManager().redo());
	QCOMPARE(gap_flags_at(0), full_gap);
	
	// Another click on the segment shows it again.
	click(on_straight);
	QCOMPARE(gap_flags_at(0), 0);
	
	// A click on a curve changes the start of the curve, not its control points.
	click(on_curve);
	QCOMPARE(gap_flags_at(0), 0);
	QCOMPARE(gap_flags_at(1), full_gap);
	QCOMPARE(gap_flags_at(2), 0);
	QCOMPARE(gap_flags_at(3), 0);
	QCOMPARE(gap_flags_at(4), 0);
	click(on_curve);
	QCOMPARE(gap_flags_at(1), 0);
	
	// Click with Shift, the cursor being on the left side in direction of the
	// path: changes only the left border. However, for a symbol which has no
	// such border, this would have no visible effect, so the line is hidden.
	auto const left_pos  = on_straight + QPoint(0, -2);
	auto const right_pos = on_straight + QPoint(0, 2);
	click(left_pos, Qt::ShiftModifier);
	QCOMPARE(gap_flags_at(0), full_gap);
	QVERIFY(map.map->undoManager().undo());
	QCOMPARE(gap_flags_at(0), 0);
	
	map.line_symbol->setHasBorder(true);
	map.line_symbol->getBorder().color = map.line_symbol->getColor();
	map.line_symbol->getBorder().width = 100;
	map.line_symbol->getRightBorder() = map.line_symbol->getBorder();
	click(left_pos, Qt::ShiftModifier);
	QCOMPARE(gap_flags_at(0), int(MapCoord::NoLeftBorder));
	click(right_pos, Qt::ShiftModifier);
	QCOMPARE(gap_flags_at(0), int(MapCoord::NoLeftBorder | MapCoord::NoRightBorder));
	click(left_pos, Qt::ShiftModifier);
	QCOMPARE(gap_flags_at(0), int(MapCoord::NoRightBorder));
	QCOMPARE(gap_flags_at(1), 0);
	
	// A click without Shift on a segment with any gap shows it as a whole.
	click(on_straight);
	QCOMPARE(gap_flags_at(0), 0);
	
	// The line is never hidden while a border remains visible: A click with
	// Shift on a hidden segment shows the line and the border on this side.
	click(on_straight);
	QCOMPARE(gap_flags_at(0), full_gap);
	click(left_pos, Qt::ShiftModifier);
	QCOMPARE(gap_flags_at(0), int(MapCoord::NoRightBorder));
	click(on_straight);
	QCOMPARE(gap_flags_at(0), 0);
	
	// In a combined symbol, the borders of a dashed line next to another line
	// (cf. "all dashed" double lines in OCD files) are not hidden separately.
	{
		auto* center_line = new LineSymbol();
		center_line->setLineWidth(0.2);
		center_line->setColor(map.line_symbol->getColor());
		auto* combined_symbol = new CombinedSymbol();
		combined_symbol->setNumParts(2);
		combined_symbol->setPart(0, map.line_symbol, false);
		combined_symbol->setPart(1, center_line, true);
		map.map->addSymbol(combined_symbol, 1);
		map.map->getCurrentPart()->getObject(0)->setSymbol(combined_symbol, true);
		click(left_pos, Qt::ShiftModifier);
		QCOMPARE(gap_flags_at(0), int(MapCoord::NoLeftBorder));
		click(left_pos, Qt::ShiftModifier);
		QCOMPARE(gap_flags_at(0), 0);
		map.line_symbol->setDashed(true);
		click(left_pos, Qt::ShiftModifier);
		QCOMPARE(gap_flags_at(0), full_gap);
		click(left_pos, Qt::ShiftModifier);
		QCOMPARE(gap_flags_at(0), 0);
		map.line_symbol->setDashed(false);
		map.map->getCurrentPart()->getObject(0)->setSymbol(map.line_symbol, true);
	}
	
	// Objects without a line do not get gaps.
	{
		auto* area_symbol = new AreaSymbol();
		area_symbol->setColor(map.line_symbol->getColor());
		map.map->addSymbol(area_symbol, 1);
		auto const undo_steps = map.map->undoManager().undoStepCount();
		map.map->getCurrentPart()->getObject(0)->setSymbol(area_symbol, true);
		click(on_straight);
		QCOMPARE(gap_flags_at(0), 0);
		click(left_pos, Qt::ShiftModifier);
		QCOMPARE(gap_flags_at(0), 0);
		QCOMPARE(map.map->undoManager().undoStepCount(), undo_steps);
		map.map->getCurrentPart()->getObject(0)->setSymbol(map.line_symbol, true);
	}
	
	// Without the space key, a click does not change gaps.
	click(on_straight);
	QCOMPARE(gap_flags_at(0), full_gap);
	QTest::keyRelease(editor.map_widget, Qt::Key_Space);
	click(on_straight);
	QCOMPARE(gap_flags_at(0), full_gap);
	QCOMPARE(current_object()->getCoordinateCount(), MapCoordVector::size_type(5));
	QCOMPARE(map.map->getFirstSelectedObject(), current_object());
	
	// Cleanup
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
