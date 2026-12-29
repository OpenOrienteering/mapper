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

#include "raster_map_importer_t.h"

#include <cmath>
#include <memory>
#include <vector>
#include <QtTest>
#include <QAbstractButton>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QApplication>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>

#include "test_config.h"
#include "global.h"
#include "core/map.h"
#include "core/map_part.h"
#include "core/map_view.h"
#include "core/objects/object.h"
#include "core/symbols/area_symbol.h"
#include "core/symbols/line_symbol.h"
#include "core/symbols/point_symbol.h"
#include "core/symbols/symbol.h"
#include "fileformats/file_format_registry.h"
#include "fileformats/file_import_export.h"
#include "gui/main_window.h"
#include "gui/map/map_editor.h"
#include "import/raster_analysis.h"
#include "import/raster_import_dialog.h"
#include "import/raster_map_importer.h"
#include "import/raster_object_extractor.h"
#include "import/raster_reference_dialog.h"
#include "templates/template.h"
#include "templates/template_image.h"
#include "undo/undo_manager.h"
#include "util/util.h"

using namespace OpenOrienteering;

namespace {

double imageDpi(const QImage& image)
{
	auto const dpi = 0.5 * (image.dotsPerMeterX() + image.dotsPerMeterY()) * 0.0254;
	return dpi >= 10.0 && dpi <= 100000.0 ? dpi : 300.0;
}

RasterMapImporter::ColorMapping defaultMapping(const RasterMapImporter::ColorInfo& color)
{
	RasterMapImporter::ColorMapping mapping;
	mapping.color = color.rgb;
	mapping.area_symbol = color.default_area_symbol;
	mapping.line_symbol = color.default_line_symbol;
	mapping.hatch_symbol = color.default_hatch_symbol;
	return mapping;
}

void acceptReferenceDialogWhenShown(QWidget* parent)
{
	auto* timer = new QTimer(parent);
	timer->setInterval(50);
	QObject::connect(timer, &QTimer::timeout, parent, [parent, timer]() {
		auto* reference_dialog = parent->findChild<RasterReferenceDialog*>();
		if (reference_dialog && reference_dialog->isVisible())
		{
			timer->stop();
			reference_dialog->accept();
		}
	});
	timer->start();
}

TemplateImage* addImageTemplate(const QString& image_path, Map& map, double dpi)
{
	auto templ = std::make_unique<TemplateImage>(image_path, &map);
	if (!templ->loadTemplateFileImpl())
		return nullptr;
	auto const template_scale = 25.4 / dpi;
	templ->setTemplateScaleX(template_scale);
	templ->setTemplateScaleY(template_scale);
	templ->setTemplateShear(0);
	templ->setTemplateRotation(0);
	templ->setTemplatePosition(MapCoord{});
	templ->setTemplateState(Template::Loaded);
	auto* pointer = templ.get();
	map.addTemplate(-1, std::move(templ));
	return pointer;
}

int countBlueLinePixels(const QImage& image, int x, int y0 = 0, int y1 = -1)
{
	int count = 0;
	if (y1 < 0)
		y1 = image.height() - 1;
	for (int y = y0; y <= y1 && y < image.height(); ++y)
	{
		auto const color = QColor::fromRgb(image.pixel(x, y));
		if (color.hsvSaturationF() >= 0.30f && color.valueF() > 0.43f)
		{
			auto const hue = color.hsvHueF() * 360.0f;
			if (hue >= 165.0f && hue <= 215.0f)
				++count;
		}
	}
	return count;
}

}  // namespace


void RasterMapImporterTest::initTestCase()
{
	Q_INIT_RESOURCE(resources);
	doStaticInitializations();
	auto const base_dir = QDir(QString::fromUtf8(MAPPER_TEST_SOURCE_DIR)).absoluteFilePath(QStringLiteral(".."));
	QDir::addSearchPath(QStringLiteral("data"), base_dir);
}

void RasterMapImporterTest::forestSampleTest()
{
	auto const base_dir = QDir(QString::fromUtf8(MAPPER_TEST_SOURCE_DIR)).absoluteFilePath(QStringLiteral(".."));
	QString const image_path = base_dir + QStringLiteral("/examples/forest sample.png");
	QString const symbol_set_path = base_dir + QStringLiteral("/symbol sets/10000/ISOM 2017-2_10000.omap");
	QVERIFY2(QFileInfo::exists(image_path), qPrintable(image_path));
	QVERIFY2(QFileInfo::exists(symbol_set_path), qPrintable(symbol_set_path));
	
	Map map;
	auto importer = FileFormats.makeImporter(symbol_set_path, map, nullptr);
	QVERIFY(importer);
	importer->setLoadSymbolsOnly(true);
	QVERIFY(importer->doImport());
	
	for (int i = map.getNumSymbols(); i > 0; i = qMin(i, map.getNumSymbols()))
	{
		--i;
		auto* symbol = map.getSymbol(i);
		if (symbol->isHidden() && !map.existsObjectWithSymbol(symbol))
			map.deleteSymbol(i);
	}
	
	QImage image(image_path);
	QVERIFY(!image.isNull());
	auto const dpi = imageDpi(image);
	
	RasterMapImporter raster_importer(image, map, dpi);
	auto const& colors = raster_importer.colors();
	QCOMPARE(colors.size(), 10);
	
	bool found_contour = false;
	bool white_ignored = false;
	bool found_black = false;
	bool found_green_hatch = false;
	const Symbol* building_symbol = nullptr;
	const Symbol* road_symbol = nullptr;
	const Symbol* hatch_symbol = nullptr;
	QList<RasterMapImporter::ColorMapping> mappings;
	for (auto const& color : colors)
	{
		if (color.rgb == 0xd15c00)
		{
			QVERIFY(color.default_line_symbol);
			QCOMPARE(color.default_line_symbol->getType(), Symbol::Line);
			QVERIFY(color.default_line_symbol->getName().contains(QStringLiteral("Contour")));
			found_contour = true;
		}
		if (color.rgb == 0xffffff)
		{
			QVERIFY(!color.default_area_symbol);
			QVERIFY(!color.default_line_symbol);
			QVERIFY(!color.default_hatch_symbol);
			white_ignored = true;
		}
		if (color.rgb == 0x000000)
		{
			QVERIFY(color.area_like);
			QVERIFY(color.line_like);
			QVERIFY(color.default_area_symbol);
			QVERIFY(color.default_area_symbol->getContainedTypes().testFlag(Symbol::Area));
			QVERIFY(color.default_area_symbol->getName().contains(QStringLiteral("Building")));
			QVERIFY(color.default_line_symbol);
			QCOMPARE(color.default_line_symbol->getType(), Symbol::Line);
			QVERIFY(color.default_line_symbol->getName().contains(QStringLiteral("Road")));
			building_symbol = color.default_area_symbol;
			road_symbol = color.default_line_symbol;
			found_black = true;
		}
		if (color.rgb == 0x3dff17)
		{
			QVERIFY(color.area_like);
			QVERIFY(color.hatch_like);
			QVERIFY(color.default_area_symbol);
			QVERIFY(color.default_area_symbol->getName().contains(QStringLiteral("Vegetation: fight")));
			QVERIFY(color.default_hatch_symbol);
			QVERIFY(color.default_hatch_symbol->getName().contains(QStringLiteral("Vegetation")));
			QVERIFY(color.hatch_spacing_mm > 0.0);
			hatch_symbol = color.default_hatch_symbol;
			found_green_hatch = true;
		}
		mappings.append(defaultMapping(color));
	}
	QVERIFY(found_contour);
	QVERIFY(white_ignored);
	QVERIFY(found_black);
	QVERIFY(found_green_hatch);
	
	auto templ = std::make_unique<TemplateImage>(image_path, &map);
	QVERIFY(templ->loadTemplateFileImpl());
	auto const template_scale = 25.4 / dpi;
	templ->setTemplateScaleX(template_scale);
	templ->setTemplateScaleY(template_scale);
	templ->setTemplateShear(0);
	templ->setTemplateRotation(0);
	templ->setTemplatePosition(MapCoord{});
	templ->setTemplateState(Template::Loaded);
	auto* templ_ptr = templ.get();
	map.addTemplate(-1, std::move(templ));
	
	auto const count = raster_importer.createObjects(map, *templ_ptr, mappings);
	QVERIFY(count > 100);
	QCOMPARE(map.getNumObjects(), count);
	
	int area_objects = 0;
	int line_objects = 0;
	int building_objects = 0;
	int road_objects = 0;
	int hatch_objects = 0;
	auto const* part = map.getCurrentPart();
	auto const template_box = templ_ptr->calculateTemplateBoundingBox();
	auto const bounds = template_box.adjusted(-1, -1, 1, 1);
	for (int i = 0; i < part->getNumObjects(); ++i)
	{
		auto const* object = part->getObject(i);
		if (object->getSymbol() == building_symbol)
			++building_objects;
		if (object->getSymbol() == road_symbol)
			++road_objects;
		if (object->getSymbol() == hatch_symbol)
			++hatch_objects;
		auto const contained = object->getSymbol()->getContainedTypes();
		if (contained.testFlag(Symbol::Area))
		{
			++area_objects;
			auto const* path = object->asPath();
			for (auto const& path_part : path->parts())
				QVERIFY(path_part.isClosed());
		}
		else if (contained.testFlag(Symbol::Line))
			++line_objects;
		QVERIFY2(bounds.contains(object->getExtent()), qPrintable(object->getSymbol()->getNumberAndPlainTextName()));
	}
	QVERIFY(area_objects > 0);
	QVERIFY(line_objects > 0);
	QVERIFY(building_objects > 0);
	QVERIFY(road_objects > 0);
	QVERIFY(hatch_objects > 0);
	QVERIFY(hatch_objects < 150);
	
	map.undoManager().undo();
	QCOMPARE(map.getNumObjects(), 0);
	map.undoManager().redo();
	QCOMPARE(map.getNumObjects(), count);
}

void RasterMapImporterTest::completeMapTest()
{
	auto const base_dir = QDir(QString::fromUtf8(MAPPER_TEST_SOURCE_DIR)).absoluteFilePath(QStringLiteral(".."));
	QString const image_path = base_dir + QStringLiteral("/examples/complete map.png");
	QString const map_path = base_dir + QStringLiteral("/examples/complete map.omap");
	QVERIFY2(QFileInfo::exists(image_path), qPrintable(image_path));
	QVERIFY2(QFileInfo::exists(map_path), qPrintable(map_path));
	
	QImage image(image_path);
	QVERIFY(!image.isNull());
	auto const dpi = imageDpi(image);
	
	Map map;
	auto importer = FileFormats.makeImporter(map_path, map, nullptr);
	QVERIFY(importer);
	importer->setLoadSymbolsOnly(true);
	QVERIFY(importer->doImport());
	
	RasterMapImporter raster_importer(image, map, dpi);
	auto const& colors = raster_importer.colors();
	QVERIFY(colors.size() >= 15);
	bool found_building = false;
	const Symbol* out_of_bounds_symbol = nullptr;
	for (auto const& color : colors)
	{
		if (color.rgb == 0x595959)
		{
			QVERIFY(color.default_area_symbol);
			QVERIFY(color.default_area_symbol->getName().contains(QStringLiteral("Building")));
			QVERIFY(color.default_area_symbol->getContainedTypes().testFlag(Symbol::Area));
			found_building = true;
		}
		if (color.rgb == 0x000000)
		{
			QVERIFY(color.area_like);
			QVERIFY(color.line_like);
			QVERIFY(color.default_line_symbol);
			QCOMPARE(color.default_line_symbol->getType(), Symbol::Line);
		}
		if (color.rgb == 0x7f7f7f)
		{
			QVERIFY(color.default_line_symbol);
			QVERIFY(color.default_line_symbol->getName().contains(QStringLiteral("wall")));
		}
		if (color.rgb == 0xcc00ff)
		{
			QVERIFY(color.hatch_like);
			QVERIFY(color.default_hatch_symbol);
			QVERIFY(color.default_hatch_symbol->getName().contains(QStringLiteral("Out-of-bounds")));
			out_of_bounds_symbol = color.default_hatch_symbol;
		}
	}
	QVERIFY(found_building);
	
	QList<RasterMapImporter::ColorMapping> mappings;
	for (auto const& color : colors)
		mappings.append(defaultMapping(color));
	
	auto templ = std::make_unique<TemplateImage>(image_path, &map);
	QVERIFY(templ->loadTemplateFileImpl());
	auto const template_scale = 25.4 / dpi;
	templ->setTemplateScaleX(template_scale);
	templ->setTemplateScaleY(template_scale);
	templ->setTemplateShear(0);
	templ->setTemplateRotation(0);
	templ->setTemplatePosition(MapCoord{});
	templ->setTemplateState(Template::Loaded);
	auto* templ_ptr = templ.get();
	map.addTemplate(-1, std::move(templ));
	
	auto const count = raster_importer.createObjects(map, *templ_ptr, mappings);
	QVERIFY(count > 500);
	QCOMPARE(map.getNumObjects(), count);
	
	int area_objects = 0;
	int line_objects = 0;
	int multipart_area_objects = 0;
	int hatch_area_objects = 0;
	auto const* part = map.getCurrentPart();
	for (int i = 0; i < part->getNumObjects(); ++i)
	{
		auto const* object = part->getObject(i);
		if (object->getSymbol() == out_of_bounds_symbol)
			++hatch_area_objects;
		auto const contained = object->getSymbol()->getContainedTypes();
		if (contained.testFlag(Symbol::Area))
		{
			++area_objects;
			auto const* path = object->asPath();
			for (auto const& path_part : path->parts())
				QVERIFY(path_part.isClosed());
			if (path->parts().size() > 1)
				++multipart_area_objects;
		}
		else if (contained.testFlag(Symbol::Line))
			++line_objects;
	}
	QVERIFY(area_objects > 50);
	QVERIFY(line_objects > 50);
	QVERIFY(multipart_area_objects > 0);
	QVERIFY(out_of_bounds_symbol);
	QVERIFY(hatch_area_objects > 0);
}

void RasterMapImporterTest::dialogSmokeTest()
{
	RasterImportDialog dialog;
	QVERIFY(!dialog.windowTitle().isEmpty());
	auto* remove_north_lines = dialog.findChild<QCheckBox*>(QStringLiteral("removeNorthLinesCheck"));
	QVERIFY(remove_north_lines);
	QVERIFY(remove_north_lines->isChecked());
}

void RasterMapImporterTest::dialogImportFlowTest()
{
	auto const base_dir = QDir(QString::fromUtf8(MAPPER_TEST_SOURCE_DIR)).absoluteFilePath(QStringLiteral(".."));
	QString const image_path = base_dir + QStringLiteral("/examples/forest sample.png");
	
	RasterImportDialog dialog;
	auto* image_edit = dialog.findChild<QLineEdit*>(QStringLiteral("imageEdit"));
	auto* scale_combo = dialog.findChild<QComboBox*>(QStringLiteral("scaleCombo"));
	auto* symbol_set_list = dialog.findChild<QListWidget*>(QStringLiteral("symbolSetList"));
	auto* analyze_button = dialog.findChild<QPushButton*>(QStringLiteral("analyzeButton"));
	QVERIFY(image_edit && scale_combo && symbol_set_list && analyze_button);
	
	scale_combo->setEditText(QStringLiteral("10000"));
	for (auto* check_box : dialog.findChildren<QCheckBox*>())
	{
		check_box->setChecked(false);
		check_box->setChecked(true);
	}
	image_edit->setText(image_path);
	QMetaObject::invokeMethod(&dialog, "updateImagePreview");
	auto* dpi_radio = dialog.findChild<QRadioButton*>(QStringLiteral("dpiRadio"));
	auto* dpi_spin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("dpiSpin"));
	QVERIFY(dpi_radio && dpi_spin);
	dpi_radio->setChecked(true);
	dpi_spin->setValue(300.0);
	
	QListWidgetItem* chosen_item = nullptr;
	for (int i = 0; i < symbol_set_list->count(); ++i)
	{
		auto* item = symbol_set_list->item(i);
		if (item->data(Qt::UserRole).toString().contains(QStringLiteral("ISOM 2017-2_10000")))
		{
			chosen_item = item;
			break;
		}
	}
	QVERIFY(chosen_item);
	symbol_set_list->setCurrentItem(chosen_item);
	
	// The reference colors dialog opens after Analyze; accept its suggestions.
	// The wizard then creates the template and the map objects in one go.
	acceptReferenceDialogWhenShown(&dialog);
	analyze_button->click();
	QCOMPARE(dialog.result(), int(QDialog::Accepted));
	
	auto map = dialog.takeMap();
	QVERIFY(map);
	QVERIFY(!dialog.image().isNull());
	QCOMPARE(dialog.dpi(), 300.0);
	
	// The image is added as a template and the objects are created by the wizard.
	QCOMPARE(map->getNumTemplates(), 1);
	auto* templ = map->getTemplate(0);
	QVERIFY(templ);
	int const object_count = map->getNumObjects();
	QVERIFY2(object_count > 100, qPrintable(QStringLiteral("objects=%1").arg(object_count)));
	
	// The whole import is undone and redone as a single step.
	map->undoManager().undo();
	QCOMPARE(map->getNumObjects(), 0);
	map->undoManager().redo();
	QCOMPARE(map->getNumObjects(), object_count);
	
	// Continue with the steps performed by MainWindow::showImportRasterMapWizard().
	auto* window = new MainWindow();
	auto* map_view = new MapView { map.get() };
	map_view->setTemplateVisibility(templ, { 1.0f, true });
	window->setController(new MapEditorController(MapEditorController::MapEditor, map.release(), map_view), QString(), nullptr);
	window->show();
	QTest::qWait(50);
	QVERIFY(window->isVisible());
	window->deleteLater();
	QTest::qWait(50);
}


void RasterMapImporterTest::dialogPaperSizeTest()
{
	auto const base_dir = QDir(QString::fromUtf8(MAPPER_TEST_SOURCE_DIR)).absoluteFilePath(QStringLiteral(".."));
	QString const image_path = base_dir + QStringLiteral("/examples/forest sample.png");
	QImage const source_image(image_path);
	QVERIFY(!source_image.isNull());
	
	RasterImportDialog dialog;
	auto* image_edit = dialog.findChild<QLineEdit*>(QStringLiteral("imageEdit"));
	auto* dpi_radio = dialog.findChild<QRadioButton*>(QStringLiteral("dpiRadio"));
	auto* paper_radio = dialog.findChild<QRadioButton*>(QStringLiteral("paperRadio"));
	auto* dpi_spin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("dpiSpin"));
	auto* width_spin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("widthSpin"));
	auto* height_spin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("heightSpin"));
	auto* paper_dpi_label = dialog.findChild<QLabel*>(QStringLiteral("paperDpiLabel"));
	auto* scale_combo = dialog.findChild<QComboBox*>(QStringLiteral("scaleCombo"));
	auto* symbol_set_list = dialog.findChild<QListWidget*>(QStringLiteral("symbolSetList"));
	auto* analyze_button = dialog.findChild<QPushButton*>(QStringLiteral("analyzeButton"));
	QVERIFY(image_edit && dpi_radio && paper_radio && dpi_spin && width_spin && height_spin
	        && paper_dpi_label && scale_combo && symbol_set_list && analyze_button);
	
	image_edit->setText(image_path);
	QMetaObject::invokeMethod(&dialog, "updateImagePreview");
	
	// Paper size is the default once an image is loaded, initialised from metadata DPI if available.
	QVERIFY(paper_radio->isChecked());
	QVERIFY(width_spin->isEnabled());
	QVERIFY(height_spin->isEnabled());
	QVERIFY(!dpi_spin->isEnabled());
	
	double metadata_dpi = 0.0;
	if (source_image.dotsPerMeterX() > 0 && source_image.dotsPerMeterY() > 0)
	{
		auto const dpi = (source_image.dotsPerMeterX() + source_image.dotsPerMeterY()) * 0.0254 / 2.0;
		if (dpi >= 10.0 && dpi <= 100000.0)
			metadata_dpi = dpi;
	}
	if (metadata_dpi > 0.0)
		QVERIFY(qAbs(dpi_spin->value() - metadata_dpi) < 0.5);
	else
		QCOMPARE(dpi_spin->value(), 300.0);
	
	auto const initial_width = width_spin->value();
	QVERIFY(qAbs(initial_width - source_image.width() * 25.4 / dpi_spin->value()) < 0.05);
	QVERIFY(qAbs(height_spin->value() - source_image.height() * 25.4 / dpi_spin->value()) < 0.05);
	QVERIFY(!paper_dpi_label->text().isEmpty());
	
	// Editing width keeps the aspect ratio.
	width_spin->setValue(200.0);
	QVERIFY(qAbs(height_spin->value() - 200.0 * source_image.height() / source_image.width()) < 0.05);
	
	// Switching to DPI mode updates the paper dimensions from the DPI value.
	dpi_radio->setChecked(true);
	QVERIFY(dpi_spin->isEnabled());
	QVERIFY(!width_spin->isEnabled());
	dpi_spin->setValue(150.0);
	QVERIFY(qAbs(width_spin->value() - source_image.width() * 25.4 / 150.0) < 0.05);
	QVERIFY(qAbs(height_spin->value() - source_image.height() * 25.4 / 150.0) < 0.05);
	
	// Back to paper size; the saved DPI must be derived from the entered paper width.
	paper_radio->setChecked(true);
	width_spin->setValue(200.0);
	
	scale_combo->setEditText(QStringLiteral("10000"));
	for (auto* check_box : dialog.findChildren<QCheckBox*>())
	{
		check_box->setChecked(false);
		check_box->setChecked(true);
	}
	QListWidgetItem* chosen_item = nullptr;
	for (int i = 0; i < symbol_set_list->count(); ++i)
	{
		auto* item = symbol_set_list->item(i);
		if (item->data(Qt::UserRole).toString().contains(QStringLiteral("ISOM 2017-2_10000")))
		{
			chosen_item = item;
			break;
		}
	}
	QVERIFY(chosen_item);
	symbol_set_list->setCurrentItem(chosen_item);
	acceptReferenceDialogWhenShown(&dialog);
	analyze_button->click();
	QVERIFY(!dialog.image().isNull());
	auto const expected_dpi = source_image.width() * 25.4 / 200.0;
	QVERIFY(qAbs(dialog.dpi() - expected_dpi) < 0.01);
	QVERIFY(dialog.takeMap());
}

void RasterMapImporterTest::dialogUnderlayOnlyTest()
{
	auto const base_dir = QDir(QString::fromUtf8(MAPPER_TEST_SOURCE_DIR)).absoluteFilePath(QStringLiteral(".."));
	QString const image_path = base_dir + QStringLiteral("/examples/forest sample.png");
	
	QSettings settings;
	settings.beginGroup(QStringLiteral("NewMapDialog"));
	auto const saved_import_objects = settings.value(QStringLiteral("ImportMapObjects"));
	settings.endGroup();
	
	auto const prepareDialog = [](RasterImportDialog& dialog, const QString& path) {
		auto* image_edit = dialog.findChild<QLineEdit*>(QStringLiteral("imageEdit"));
		auto* scale_combo = dialog.findChild<QComboBox*>(QStringLiteral("scaleCombo"));
		auto* symbol_set_list = dialog.findChild<QListWidget*>(QStringLiteral("symbolSetList"));
		auto* analyze_button = dialog.findChild<QPushButton*>(QStringLiteral("analyzeButton"));
		if (!image_edit || !scale_combo || !symbol_set_list || !analyze_button)
			return;
		scale_combo->setEditText(QStringLiteral("10000"));
		image_edit->setText(path);
		QMetaObject::invokeMethod(&dialog, "updateImagePreview");
		auto* dpi_radio = dialog.findChild<QRadioButton*>(QStringLiteral("dpiRadio"));
		auto* dpi_spin = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("dpiSpin"));
		if (dpi_radio && dpi_spin)
		{
			dpi_radio->setChecked(true);
			dpi_spin->setValue(300.0);
		}
		QListWidgetItem* chosen_item = nullptr;
		for (int i = 0; i < symbol_set_list->count(); ++i)
		{
			auto* item = symbol_set_list->item(i);
			if (item->data(Qt::UserRole).toString().contains(QStringLiteral("ISOM 2017-2_10000")))
			{
				chosen_item = item;
				break;
			}
		}
		symbol_set_list->setCurrentItem(chosen_item);
	};
	
	// The wizard opened in underlay-only mode adds the image template only.
	{
		RasterImportDialog dialog(RasterImportDialog::Mode::UnderlayOnly);
		QCOMPARE(dialog.mode(), RasterImportDialog::Mode::UnderlayOnly);
		auto* import_objects = dialog.findChild<QCheckBox*>(QStringLiteral("importObjectsCheck"));
		auto* remove_north_lines = dialog.findChild<QCheckBox*>(QStringLiteral("removeNorthLinesCheck"));
		auto* analyze_button = dialog.findChild<QPushButton*>(QStringLiteral("analyzeButton"));
		QVERIFY(import_objects && remove_north_lines && analyze_button);
		QVERIFY(!import_objects->isChecked());
		QVERIFY(import_objects->isHidden());
		QVERIFY(remove_north_lines->isHidden());
		QVERIFY(analyze_button->text().contains(QStringLiteral("Create")));
		
		prepareDialog(dialog, image_path);
		analyze_button->click();
		QCOMPARE(dialog.result(), int(QDialog::Accepted));
		
		QVERIFY(!dialog.image().isNull());
		QCOMPARE(dialog.dpi(), 300.0);
		auto map = dialog.takeMap();
		QVERIFY(map);
		QCOMPARE(map->getNumTemplates(), 1);
		QCOMPARE(map->getNumObjects(), 0);
		QVERIFY(map->getNumSymbols() > 0);
		QVERIFY(!map->undoManager().canUndo());
		auto* templ = map->getTemplate(0);
		QVERIFY(templ);
		QVERIFY(templ->getTemplateState() == Template::Loaded);
		QVERIFY(qAbs(templ->getTemplateScaleX() - 25.4 / 300.0) < 1e-9);
		QVERIFY(qAbs(templ->getTemplateScaleY() - 25.4 / 300.0) < 1e-9);
		QVERIFY(templ->templatePosition() == MapCoord{});
	}
	
	// Unchecking the automatic object import in the full wizard has the same effect.
	{
		RasterImportDialog dialog;
		QCOMPARE(dialog.mode(), RasterImportDialog::Mode::FullImport);
		auto* import_objects = dialog.findChild<QCheckBox*>(QStringLiteral("importObjectsCheck"));
		auto* analyze_button = dialog.findChild<QPushButton*>(QStringLiteral("analyzeButton"));
		QVERIFY(import_objects && analyze_button);
		import_objects->setChecked(true);
		QVERIFY(analyze_button->text().contains(QStringLiteral("Analyze")));
		import_objects->setChecked(false);
		QVERIFY(analyze_button->text().contains(QStringLiteral("Create")));
		prepareDialog(dialog, image_path);
		analyze_button->click();
		QCOMPARE(dialog.result(), int(QDialog::Accepted));
		auto map = dialog.takeMap();
		QVERIFY(map);
		QCOMPARE(map->getNumTemplates(), 1);
		QCOMPARE(map->getNumObjects(), 0);
	}
	
	settings.beginGroup(QStringLiteral("NewMapDialog"));
	if (saved_import_objects.isValid())
		settings.setValue(QStringLiteral("ImportMapObjects"), saved_import_objects);
	else
		settings.remove(QStringLiteral("ImportMapObjects"));
	settings.endGroup();
}

void RasterMapImporterTest::northLineRemovalTest()
{
	auto const base_dir = QDir(QString::fromUtf8(MAPPER_TEST_SOURCE_DIR)).absoluteFilePath(QStringLiteral(".."));
	QString complete_path = base_dir;
	complete_path += QStringLiteral("/examples/complete map.png");
	QString forest_path = base_dir;
	forest_path += QStringLiteral("/examples/forest sample.png");
	
	QImage complete(complete_path);
	QVERIFY(!complete.isNull());
	// Blended pixel of the north line at x = 297 over a white area.
	QCOMPARE(complete.pixel(297, 518), qRgb(0x38, 0xd6, 0xff));
	// Inside one of the blue triangular north arrow markers.
	QCOMPARE(complete.pixel(121, 815), qRgb(0x21, 0xd1, 0xff));
	auto const lines_before = countBlueLinePixels(complete, 297);
	QVERIFY(lines_before > 400);
	
	auto const complete_result = RasterMapImporter::removeNorthLines(complete);
	QCOMPARE(complete_result.lines, 5);
	QCOMPARE(complete_result.arrows, 3);
	// The line over a white area is filled with white, the arrow marker too.
	QCOMPARE(complete.pixel(297, 518), qRgb(255, 255, 255));
	QCOMPARE(complete.pixel(121, 815), qRgb(255, 255, 255));
	// The lines (x = 110, 297, 485, 672, 860) are gone; only a few pixels where
	// the line crosses blue map features remain. Column 110 also crosses the
	// blue logo at the bottom, so it is checked only within the map area.
	for (auto const x : { 297, 485, 672, 860 })
	{
		QVERIFY2(countBlueLinePixels(complete, x) <= 16,
		         qPrintable(QStringLiteral("x=%1, remaining=%2").arg(x).arg(countBlueLinePixels(complete, x))));
	}
	QVERIFY(countBlueLinePixels(complete, 110, 1000, 1350) <= 16);
	// The line pixel over a black/brown boundary is replaced by a neighbouring color.
	QVERIFY(complete.pixel(297, 534) == complete.pixel(296, 534)
	        || complete.pixel(297, 534) == complete.pixel(298, 534));
	
	QImage forest(forest_path);
	QVERIFY2(!forest.isNull(), qPrintable(forest_path));
	forest = forest.convertToFormat(QImage::Format_RGB32);
	QImage const forest_original = forest.copy();
	auto const forest_result = RasterMapImporter::removeNorthLines(forest);
	QCOMPARE(forest_result.lines, 0);
	QCOMPARE(forest_result.arrows, 0);
	QVERIFY(forest == forest_original);
	
	// A wider line is filled from both sides: the left half continues the area
	// on the left, the right half continues the area on the right.
	QImage synthetic(220, 80, QImage::Format_RGB32);
	auto const fill_rect = [&synthetic](int x0, int x1, QRgb color) {
		for (int y = 0; y < synthetic.height(); ++y)
		{
			for (int x = x0; x <= x1; ++x)
				synthetic.setPixel(x, y, color);
		}
	};
	QRgb const color_a = qRgb(0x9e, 0xba, 0x1d);
	QRgb const color_b = qRgb(0xf6, 0xda, 0xc5);
	QRgb const line_color = qRgb(0x21, 0xd1, 0xff);
	fill_rect(0, 49, color_a);
	fill_rect(50, 99, color_b);
	fill_rect(100, 149, color_a);
	fill_rect(150, 219, color_b);
	fill_rect(48, 51, line_color);
	fill_rect(98, 101, line_color);
	fill_rect(148, 151, line_color);
	fill_rect(198, 201, line_color);
	auto const synthetic_result = RasterMapImporter::removeNorthLines(synthetic);
	QCOMPARE(synthetic_result.lines, 4);
	QCOMPARE(synthetic_result.arrows, 0);
	for (auto const y : { 5, 40, 75 })
	{
		QCOMPARE(synthetic.pixel(48, y), color_a);
		QCOMPARE(synthetic.pixel(49, y), color_a);
		QCOMPARE(synthetic.pixel(50, y), color_b);
		QCOMPARE(synthetic.pixel(51, y), color_b);
		QCOMPARE(synthetic.pixel(98, y), color_b);
		QCOMPARE(synthetic.pixel(99, y), color_b);
		QCOMPARE(synthetic.pixel(100, y), color_a);
		QCOMPARE(synthetic.pixel(101, y), color_a);
		QCOMPARE(synthetic.pixel(148, y), color_a);
		QCOMPARE(synthetic.pixel(149, y), color_a);
		QCOMPARE(synthetic.pixel(150, y), color_b);
		QCOMPARE(synthetic.pixel(151, y), color_b);
		QCOMPARE(synthetic.pixel(198, y), color_b);
		QCOMPARE(synthetic.pixel(201, y), color_b);
	}
}


void RasterMapImporterTest::colorQuantizationTest()
{
	auto const base_dir = QDir(QString::fromUtf8(MAPPER_TEST_SOURCE_DIR)).absoluteFilePath(QStringLiteral(".."));
	QString const symbol_set_path = base_dir + QStringLiteral("/symbol sets/10000/ISOM 2017-2_10000.omap");
	QString const complete_map_path = base_dir + QStringLiteral("/examples/complete map.omap");
	QString const sprint_symbol_set_path = base_dir + QStringLiteral("/symbol sets/4000/ISSprOM 2019_4000.omap");
	QVERIFY2(QFileInfo::exists(symbol_set_path), qPrintable(symbol_set_path));
	QVERIFY2(QFileInfo::exists(complete_map_path), qPrintable(complete_map_path));
	QVERIFY2(QFileInfo::exists(sprint_symbol_set_path), qPrintable(sprint_symbol_set_path));
	
	auto const loadSymbols = [](const QString& path) {
		auto map = std::make_unique<Map>();
		auto importer = FileFormats.makeImporter(path, *map, nullptr);
		if (!importer)
			return std::unique_ptr<Map>();
		importer->setLoadSymbolsOnly(true);
		if (!importer->doImport())
			return std::unique_ptr<Map>();
		return map;
	};
	auto const fillColumns = [](QImage& image, const QVector<QRgb>& colors) {
		for (int y = 0; y < image.height(); ++y)
		{
			auto* line = reinterpret_cast<QRgb*>(image.scanLine(y));
			for (int x = 0; x < image.width(); ++x)
				line[x] = colors[qBound(0, x, colors.size() - 1)];
		}
	};
	
	// A 50/50 antialiased seam between two areas is closer to the palette's
	// "Upper brown 50%" than to either area, but must snap to one of the areas.
	{
		QImage image(120, 80, QImage::Format_RGB32);
		QRgb const white = qRgb(255, 255, 255);
		QRgb const brown = qRgb(0xd1, 0x5c, 0x00);
		QRgb const seam = qRgb(232, 173, 127);
		QVector<QRgb> columns;
		for (int x = 0; x < image.width(); ++x)
			columns.append(x < 60 ? white : x == 60 ? seam : brown);
		fillColumns(image, columns);
		
		auto map = loadSymbols(symbol_set_path);
		QVERIFY(map);
		RasterMapImporter raster_importer(image, *map, 96.0);
		auto const& colors = raster_importer.colors();
		QCOMPARE(colors.size(), 2);
		qint64 total = 0;
		bool found_white = false;
		bool found_brown = false;
		for (auto const& color : colors)
		{
			QVERIFY2(color.rgb != 0xe8a774, "Blend seam was kept as a separate color class");
			total += color.pixel_count;
			found_white = found_white || color.rgb == 0xffffff;
			found_brown = found_brown || color.rgb == 0xd15c00;
		}
		QVERIFY(found_white);
		QVERIFY(found_brown);
		QCOMPARE(total, qint64(image.width()) * image.height());
	}
	
	// Antialiased edges of a thin black line over light brown must not become
	// "Black 50-65% for buildings"; the edge belongs to the side it covers.
	{
		QImage image(64, 80, QImage::Format_RGB32);
		QRgb const background = qRgb(0xf6, 0xda, 0xc5);
		QRgb const aa_light = qRgb(172, 153, 138);  // 30% black
		QRgb const black = qRgb(0, 0, 0);
		QRgb const aa_dark = qRgb(74, 65, 59);      // 70% black
		QVector<QRgb> columns;
		for (int x = 0; x < image.width(); ++x)
			columns.append(x == 20 ? aa_light : x == 21 ? black : x == 22 ? aa_dark : background);
		fillColumns(image, columns);
		
		auto map = loadSymbols(complete_map_path);
		QVERIFY(map);
		RasterMapImporter raster_importer(image, *map, 96.0);
		auto const& colors = raster_importer.colors();
		QCOMPARE(colors.size(), 2);
		qint64 total = 0;
		const RasterMapImporter::ColorInfo* black_info = nullptr;
		for (auto const& color : colors)
		{
			QVERIFY2(color.rgb != 0x595959, "Antialiased line edge was assigned to a third color");
			total += color.pixel_count;
			if (color.rgb == 0x000000)
				black_info = &color;
		}
		QVERIFY(black_info);
		QVERIFY(black_info->line_like);
		QCOMPARE(black_info->pixel_count, 2 * image.height());
		QCOMPARE(total, qint64(image.width()) * image.height());
	}
	
	// A 1 px black line with 50% gray antialiasing on white: the gray must not
	// become "Black 65%", and the line keeps its single-pixel width.
	{
		QImage image(64, 80, QImage::Format_RGB32);
		QRgb const white = qRgb(255, 255, 255);
		QRgb const gray = qRgb(128, 128, 128);
		QRgb const black = qRgb(0, 0, 0);
		QVector<QRgb> columns;
		for (int x = 0; x < image.width(); ++x)
			columns.append(x == 19 ? gray : x == 20 ? black : x == 21 ? gray : white);
		fillColumns(image, columns);
		
		auto map = loadSymbols(symbol_set_path);
		QVERIFY(map);
		RasterMapImporter raster_importer(image, *map, 96.0);
		auto const& colors = raster_importer.colors();
		QCOMPARE(colors.size(), 2);
		qint64 total = 0;
		const RasterMapImporter::ColorInfo* black_info = nullptr;
		for (auto const& color : colors)
		{
			QVERIFY2(color.rgb != 0x595959, "Antialiased line edge was assigned to a third color");
			total += color.pixel_count;
			if (color.rgb == 0x000000)
				black_info = &color;
		}
		QVERIFY(black_info);
		QVERIFY(black_info->line_like);
		QCOMPARE(black_info->pixel_count, image.height());
		QCOMPARE(total, qint64(image.width()) * image.height());
	}
	
	// A region color slightly shifted from the symbol set palette (as in maps
	// rendered with another color profile) must keep its nearest palette color
	// even though another palette color is nearly as close, instead of being
	// absorbed by the surrounding areas.
	{
		QImage image(100, 80, QImage::Format_RGB32);
		QRgb const background = qRgb(255, 255, 255);
		QRgb const paved = qRgb(240, 216, 201);   // rendered "Lower brown 30%" of another map
		QRgb const fence = qRgb(0, 0, 0);
		for (int y = 0; y < image.height(); ++y)
		{
			auto* line = reinterpret_cast<QRgb*>(image.scanLine(y));
			for (int x = 0; x < image.width(); ++x)
			{
				auto const inside = x >= 10 && x < 90 && y >= 10 && y < 70;
				auto const border = x == 10 || x == 89 || y == 10 || y == 69;
				line[x] = inside ? (border ? fence : paved) : background;
			}
		}
		
		auto map = loadSymbols(sprint_symbol_set_path);
		QVERIFY(map);
		RasterMapImporter raster_importer(image, *map, 600.0);
		auto const& colors = raster_importer.colors();
		qint64 total = 0;
		const RasterMapImporter::ColorInfo* paved_info = nullptr;
		bool found_bare_rock = false;
		for (auto const& color : colors)
		{
			total += color.pixel_count;
			if (color.rgb == 0xf1c9a9)
				paved_info = &color;
			if (color.rgb == 0xb2b2b2)
				found_bare_rock = true;
		}
		QVERIFY(paved_info);
		QVERIFY(paved_info->area_like);
		QVERIFY2(!found_bare_rock, "Shifted area color was absorbed by a neighboring color");
		QCOMPARE(paved_info->pixel_count, 78 * 58);
		QCOMPARE(total, qint64(image.width()) * image.height());
	}
	
	// A gap of several pixels in a thick black fence, filled with a color which
	// is not part of the palette: the fill color of the enclosed area must not
	// spread through the gap (pixels are compared with the reference colors
	// only, not with the colors assigned to their neighbors), and the pixels of
	// the gap which are far from any reference color take the nearest one.
	{
		QImage image(64, 64, QImage::Format_RGB32);
		QRgb const white = qRgb(255, 255, 255);
		QRgb const yellow = qRgb(0xff, 0xba, 0x36);   // "Yellow 100%" of the symbol set
		QRgb const black = qRgb(0, 0, 0);
		QRgb const overprint = qRgb(255, 0, 0);
		for (int y = 0; y < image.height(); ++y)
		{
			auto* line = reinterpret_cast<QRgb*>(image.scanLine(y));
			for (int x = 0; x < image.width(); ++x)
			{
				auto color = white;
				if (x >= 5 && x < 20 && y >= 5 && y < 59)
					color = yellow;
				if (x >= 20 && x < 28 && y >= 5 && y < 59)
					color = black;
				if (x >= 20 && x < 28 && y >= 26 && y < 38)
					color = overprint;
				line[x] = color;
			}
		}
		
		auto map = loadSymbols(sprint_symbol_set_path);
		QVERIFY(map);
		RasterMapImporter raster_importer(image, *map, 96.0);
		auto const& colors = raster_importer.colors();
		qint64 total = 0;
		const RasterMapImporter::ColorInfo* yellow_info = nullptr;
		const RasterMapImporter::ColorInfo* brown_info = nullptr;
		for (auto const& color : colors)
		{
			total += color.pixel_count;
			if (color.rgb == 0xffba36)
				yellow_info = &color;
			if (color.rgb == 0xd15c00)
				brown_info = &color;
		}
		QVERIFY(yellow_info);
		QVERIFY2(yellow_info->pixel_count < 810 + 96, "Area color spread through the gap in the fence");
		QVERIFY(brown_info);
		QCOMPARE(brown_info->pixel_count, 32);
		QCOMPARE(total, qint64(image.width()) * image.height());
	}
}


void RasterMapImporterTest::regionExtractionTest()
{
	auto const base_dir = QDir(QString::fromUtf8(MAPPER_TEST_SOURCE_DIR)).absoluteFilePath(QStringLiteral(".."));
	QString const image_path = base_dir + QStringLiteral("/examples/complete map.png");
	QString const map_path = base_dir + QStringLiteral("/examples/complete map.omap");
	QVERIFY2(QFileInfo::exists(image_path), qPrintable(image_path));
	QVERIFY2(QFileInfo::exists(map_path), qPrintable(map_path));
	
	QImage const image(image_path);
	QVERIFY(!image.isNull());
	
	Map map;
	auto importer = FileFormats.makeImporter(map_path, map, nullptr);
	QVERIFY(importer);
	importer->setLoadSymbolsOnly(true);
	QVERIFY(importer->doImport());
	
	RasterObjectExtractor extractor(image, map);
	QCOMPARE(extractor.image().size(), image.size());
	
	// A click outside the image.
	auto result = extractor.extract(QPointF(-1.0, 10.0));
	QCOMPARE(result.status, RasterObjectExtractor::Status::OutsideImage);
	QVERIFY(result.regions.empty());
	result = extractor.extract(QPointF(image.width() + 0.5, 10.0));
	QCOMPARE(result.status, RasterObjectExtractor::Status::OutsideImage);
	
	// A click on the white background: the background covers less than half of
	// this image, so it is extracted with the default options, but rejected
	// when the allowed area fraction is lower.
	result = extractor.extract(QPointF(5.5, 5.5), RasterObjectExtractor::Options{ 16, 0.3, RasterObjectExtractor::Mode::Area });
	QCOMPARE(result.status, RasterObjectExtractor::Status::TooLarge);
	QVERIFY(result.regions.empty());
	
	// A click on the grey building fill (pixel 844, 707) extracts the building.
	result = extractor.extract(QPointF(844.5, 707.5));
	QCOMPARE(result.status, RasterObjectExtractor::Status::Ok);
	QCOMPARE(result.color, QRgb(0x595959));
	QCOMPARE(result.color_name, QStringLiteral("Black 50-65% for buildings"));
	QCOMPARE(result.pixel_count, 202);
	QCOMPARE(result.regions.size(), std::size_t(1));
	QVERIFY(result.color_tolerance > 0.0);
	QRectF bounds;
	for (auto const& point : result.regions.front().outer.points)
		rectIncludeSafe(bounds, point);
	// The building fill occupies the pixels 833..855 x 701..714.
	QVERIFY(qAbs(bounds.left() - 833.0) <= 1.0);
	QVERIFY(qAbs(bounds.top() - 701.0) <= 1.0);
	QVERIFY(qAbs(bounds.right() - 856.0) <= 1.0);
	QVERIFY(qAbs(bounds.bottom() - 715.0) <= 1.0);
	
	// A tiny area is rejected.
	result = extractor.extract(QPointF(844.5, 707.5), RasterObjectExtractor::Options{ 500, 0.5, RasterObjectExtractor::Mode::Area });
	QCOMPARE(result.status, RasterObjectExtractor::Status::TooSmall);
	QVERIFY(result.regions.empty());
	QVERIFY(!RasterObjectExtractor::statusMessage(RasterObjectExtractor::Status::TooSmall).isEmpty());
	
	// A region covering more than half of the image is rejected.
	result = extractor.extract(QPointF(844.5, 707.5), RasterObjectExtractor::Options{ 16, 0.0001, RasterObjectExtractor::Mode::Area });
	QCOMPARE(result.status, RasterObjectExtractor::Status::TooLarge);
	QVERIFY(result.regions.empty());
	
	// An explicit color tolerance overrides the automatic one.
	RasterObjectExtractor::Options tolerance_options;
	tolerance_options.color_tolerance = 12.5;
	result = extractor.extract(QPointF(844.5, 707.5), tolerance_options);
	QCOMPARE(result.status, RasterObjectExtractor::Status::Ok);
	QCOMPARE(result.color_tolerance, 12.5);
	QCOMPARE(result.pixel_count, 202);
}

void RasterMapImporterTest::lineExtractionTest()
{
	// A synthetic raster with strokes of a line color: a straight stroke, a T
	// junction, a closed ring, a dashed line, a filled area and a tiny dot.
	constexpr int image_width = 140;
	constexpr int image_height = 120;
	QImage image(image_width, image_height, QImage::Format_RGB32);
	image.fill(qRgb(255, 255, 255));
	auto const black = qRgb(0, 0, 0);
	{
		QPainter painter(&image);
		// Straight stroke: 20..99 x 5..7 (3 px wide).
		painter.fillRect(20, 5, 80, 3, black);
		// T junction: 20..99 x 20..22 and 58..60 x 9..22.
		painter.fillRect(20, 20, 80, 3, black);
		painter.fillRect(58, 9, 3, 14, black);
		// Closed ring: outer 20..79 x 30..69, inner hole 26..73 x 36..63.
		painter.fillRect(20, 30, 60, 40, black);
		painter.fillRect(26, 36, 48, 28, qRgb(255, 255, 255));
		// Dashed line: 4 dashes of 15 px at y 85..87.
		for (auto const left : { 10, 33, 56, 79 })
			painter.fillRect(left, 85, 15, 3, black);
		// Filled grey area: 100..129 x 30..59.
		painter.fillRect(100, 30, 30, 30, qRgb(128, 128, 128));
		// Tiny dot: 120..121 x 100..101.
		painter.fillRect(120, 100, 2, 2, black);
	}
	
	Map map;
	auto* black_color = new MapColor();
	black_color->setRgb(MapColorRgb(0.0f, 0.0f, 0.0f));
	black_color->setOpacity(1.0f);
	black_color->setName(QStringLiteral("black"));
	map.addColor(black_color, 0);
	auto* grey_color = new MapColor();
	grey_color->setRgb(MapColorRgb(0.5f, 0.5f, 0.5f));
	grey_color->setOpacity(1.0f);
	grey_color->setName(QStringLiteral("grey"));
	map.addColor(grey_color, 1);
	auto* line_symbol = new LineSymbol();
	line_symbol->setNumberComponent(0, 102);
	line_symbol->setName(QStringLiteral("Black line"));
	line_symbol->setLineWidth(1.0);
	line_symbol->setColor(black_color);
	map.addSymbol(line_symbol, 0);
	auto* area_symbol = new AreaSymbol();
	area_symbol->setNumberComponent(0, 101);
	area_symbol->setName(QStringLiteral("Grey area"));
	area_symbol->setColor(grey_color);
	map.addSymbol(area_symbol, 1);
	
	RasterObjectExtractor extractor(image, map);
	RasterObjectExtractor::Options line_options;
	line_options.mode = RasterObjectExtractor::Mode::Line;
	line_options.min_line_length = 8.0;
	line_options.max_stroke_width = 12.0;
	line_options.max_stroke_gap = 0.0;
	
	// A click outside the image.
	auto result = extractor.extract(QPointF(-1.0, 5.0), line_options);
	QCOMPARE(result.status, RasterObjectExtractor::Status::OutsideImage);
	
	// Straight stroke: simplified to a single straight segment.
	result = extractor.extract(QPointF(30.5, 6.5), line_options);
	QCOMPARE(result.status, RasterObjectExtractor::Status::Ok);
	QCOMPARE(result.pixel_count, 80 * 3);
	QCOMPARE(result.paths.size(), std::size_t(1));
	QVERIFY(!result.paths[0].closed);
	QCOMPARE(result.paths[0].points.size(), std::size_t(2));
	QVERIFY(qAbs(result.paths[0].points.front().x() - 20.5) < 1.0);
	QVERIFY(qAbs(result.paths[0].points.front().y() - 6.5) < 1.0);
	QVERIFY(qAbs(result.paths[0].points.back().x() - 99.5) < 1.0);
	QVERIFY(qAbs(result.paths[0].points.back().y() - 6.5) < 1.0);
	
	// T junction: only the branch under the cursor is imported; it stops at
	// the junction, the other branches belong to other lines.
	result = extractor.extract(QPointF(30.5, 21.5), line_options);
	QCOMPARE(result.status, RasterObjectExtractor::Status::Ok);
	QCOMPARE(result.paths.size(), std::size_t(1));
	QVERIFY(!result.paths[0].closed);
	QCOMPARE(result.paths[0].points.size(), std::size_t(2));
	QVERIFY(qAbs(result.paths[0].points.front().x() - 20.5) < 1.0);
	QVERIFY(qAbs(result.paths[0].points.front().y() - 21.5) < 1.0);
	QVERIFY(qAbs(result.paths[0].points.back().x() - 59.5) < 1.0);
	QVERIFY(qAbs(result.paths[0].points.back().y() - 21.5) < 1.0);
	// A click on the right branch imports only that branch.
	result = extractor.extract(QPointF(80.5, 21.5), line_options);
	QCOMPARE(result.status, RasterObjectExtractor::Status::Ok);
	QCOMPARE(result.paths.size(), std::size_t(1));
	QCOMPARE(result.paths[0].points.size(), std::size_t(2));
	QVERIFY(qAbs(std::min(result.paths[0].points.front().x(), result.paths[0].points.back().x()) - 59.5) < 1.0);
	QVERIFY(qAbs(std::max(result.paths[0].points.front().x(), result.paths[0].points.back().x()) - 99.5) < 1.0);
	// A click on the vertical branch imports only the vertical branch.
	result = extractor.extract(QPointF(59.5, 15.5), line_options);
	QCOMPARE(result.status, RasterObjectExtractor::Status::Ok);
	QCOMPARE(result.paths.size(), std::size_t(1));
	QCOMPARE(result.paths[0].points.size(), std::size_t(2));
	QVERIFY2(qAbs(std::min(result.paths[0].points.front().y(), result.paths[0].points.back().y()) - 9.5) < 1.5,
	         qPrintable(QStringLiteral("vertical %1,%2 - %3,%4")
	                    .arg(result.paths[0].points.front().x()).arg(result.paths[0].points.front().y())
	                    .arg(result.paths[0].points.back().x()).arg(result.paths[0].points.back().y())));
	QVERIFY(qAbs(std::max(result.paths[0].points.front().y(), result.paths[0].points.back().y()) - 21.5) < 1.0);
	QVERIFY(qAbs(result.paths[0].points.front().x() - 59.5) < 1.0);
	QVERIFY(qAbs(result.paths[0].points.back().x() - 59.5) < 1.0);
	
	// Closed ring: one closed part with straightened sides.
	result = extractor.extract(QPointF(22.5, 50.5), line_options);
	QCOMPARE(result.status, RasterObjectExtractor::Status::Ok);
	QCOMPARE(result.paths.size(), std::size_t(1));
	QVERIFY(result.paths[0].closed);
	QVERIFY(result.paths[0].points.size() >= 3);
	QVERIFY2(result.paths[0].points.size() <= 12,
	         qPrintable(QStringLiteral("ring points=%1").arg(result.paths[0].points.size())));
	QRectF ring_bounds;
	for (auto const& point : result.paths[0].points)
		rectIncludeSafe(ring_bounds, point);
	QVERIFY2(qAbs(ring_bounds.left() - 23.0) < 2.0 && qAbs(ring_bounds.top() - 33.0) < 2.0
	         && qAbs(ring_bounds.right() - 77.0) < 2.0 && qAbs(ring_bounds.bottom() - 67.0) < 2.0,
	         qPrintable(QStringLiteral("ring extent %1,%2 %3x%4")
	                    .arg(ring_bounds.left()).arg(ring_bounds.top())
	                    .arg(ring_bounds.width()).arg(ring_bounds.height())));
	
	// Dashed line: without joining only the clicked dash is extracted.
	result = extractor.extract(QPointF(15.5, 86.5), line_options);
	QCOMPARE(result.status, RasterObjectExtractor::Status::Ok);
	QCOMPARE(result.pixel_count, 15 * 3);
	QCOMPARE(result.paths.size(), std::size_t(1));
	QVERIFY(qAbs(result.paths[0].points.front().x() - 10.5) < 1.0);
	QVERIFY(qAbs(result.paths[0].points.back().x() - 24.5) < 1.0);
	
	// With joining, the four dashes form one line.
	auto dash_options = line_options;
	dash_options.max_stroke_gap = 12.0;
	dash_options.max_joined_stroke_length = 25.0;
	dash_options.min_line_length = 4.0;
	result = extractor.extract(QPointF(15.5, 86.5), dash_options);
	QCOMPARE(result.status, RasterObjectExtractor::Status::Ok);
	QCOMPARE(result.pixel_count, 4 * 15 * 3);
	QCOMPARE(result.paths.size(), std::size_t(1));
	QVERIFY(!result.paths[0].closed);
	QVERIFY2(result.paths[0].points.size() <= 6,
	         qPrintable(QStringLiteral("dashed points=%1").arg(result.paths[0].points.size())));
	QVERIFY(qAbs(result.paths[0].points.front().x() - 10.5) < 1.0);
	QVERIFY(qAbs(result.paths[0].points.back().x() - 93.5) < 1.0);
	
	// A line with periodic short branches (like a fence symbol): the branches
	// are removed as decorations and the line is imported as a whole.
	{
		QImage fence_image(120, 40, QImage::Format_RGB32);
		fence_image.fill(qRgb(255, 255, 255));
		{
			QPainter painter(&fence_image);
			painter.fillRect(10, 20, 100, 3, black); // main line: y 20..22
			for (auto const tick_x : { 30, 60, 90 })
				painter.fillRect(tick_x, 8, 3, 15, black); // branches of ~13 px
		}
		RasterObjectExtractor fence_extractor(fence_image, map);
		// Without the decoration length the clicked segment stops at the first tick.
		auto fence_result = fence_extractor.extract(QPointF(20.5, 21.5), line_options);
		QCOMPARE(fence_result.status, RasterObjectExtractor::Status::Ok);
		QCOMPARE(fence_result.paths.size(), std::size_t(1));
		QVERIFY(qAbs(fence_result.paths[0].points.back().x() - 31.5) < 1.5);
		auto fence_options = line_options;
		fence_options.max_spur_length = 16.0;
		fence_result = fence_extractor.extract(QPointF(20.5, 21.5), fence_options);
		QCOMPARE(fence_result.status, RasterObjectExtractor::Status::Ok);
		QCOMPARE(fence_result.paths.size(), std::size_t(1));
		QVERIFY(!fence_result.paths[0].closed);
		QCOMPARE(fence_result.paths[0].points.size(), std::size_t(2));
		QVERIFY(qAbs(fence_result.paths[0].points.front().x() - 10.5) < 1.0);
		QVERIFY(qAbs(fence_result.paths[0].points.back().x() - 109.5) < 1.0);
	}
	
	// A dashed path whose last dash touches a solid line (e.g. a boundary):
	// the path is joined across the gaps and stops at the junction, the solid
	// line is not part of the imported path.
	{
		QImage path_image(120, 40, QImage::Format_RGB32);
		path_image.fill(qRgb(255, 255, 255));
		{
			QPainter painter(&path_image);
			for (auto const left : { 10, 33, 56 })
				painter.fillRect(left, 20, 15, 3, black);
			painter.fillRect(70, 8, 3, 25, black);
		}
		RasterObjectExtractor path_extractor(path_image, map);
		auto path_result = path_extractor.extract(QPointF(15.5, 21.5), dash_options);
		QCOMPARE(path_result.status, RasterObjectExtractor::Status::Ok);
		QCOMPARE(path_result.paths.size(), std::size_t(1));
		QVERIFY(!path_result.paths[0].closed);
		QVERIFY2(path_result.paths[0].points.size() <= 6,
		         qPrintable(QStringLiteral("path points=%1").arg(path_result.paths[0].points.size())));
		QVERIFY(qAbs(path_result.paths[0].points.front().x() - 10.5) < 1.0);
		QVERIFY2(qAbs(path_result.paths[0].points.back().x() - 71.5) < 2.5,
		         qPrintable(QStringLiteral("path end x=%1").arg(path_result.paths[0].points.back().x())));
		for (auto const& point : path_result.paths[0].points)
			QVERIFY(qAbs(point.y() - 21.5) < 1.5);
	}
	
	// A click on a filled area is rejected as a stroke which is too wide.
	result = extractor.extract(QPointF(110.5, 40.5), line_options);
	QCOMPARE(result.status, RasterObjectExtractor::Status::TooWide);
	QVERIFY(result.paths.empty());
	QVERIFY(!RasterObjectExtractor::statusMessage(result.status).isEmpty());
	
	// A tiny dot is too short.
	result = extractor.extract(QPointF(120.5, 100.5), line_options);
	QCOMPARE(result.status, RasterObjectExtractor::Status::TooShort);
	QVERIFY(result.paths.empty());
	QVERIFY(!RasterObjectExtractor::statusMessage(result.status).isEmpty());
	
	// A stroke network above the pixel limit is rejected.
	auto short_options = line_options;
	short_options.max_line_pixels = 100;
	result = extractor.extract(QPointF(30.5, 6.5), short_options);
	QCOMPARE(result.status, RasterObjectExtractor::Status::TooLong);
	QVERIFY(result.paths.empty());
	QVERIFY(!RasterObjectExtractor::statusMessage(result.status).isEmpty());
	
	// A higher minimum length drops the short parts.
	auto long_options = line_options;
	long_options.min_line_length = 100.0;
	result = extractor.extract(QPointF(30.5, 6.5), long_options);
	QCOMPARE(result.status, RasterObjectExtractor::Status::TooShort);
	
	// A real raster map: the black line network around a building.
	auto const base_dir = QDir(QString::fromUtf8(MAPPER_TEST_SOURCE_DIR)).absoluteFilePath(QStringLiteral(".."));
	QString const real_image_path = base_dir + QStringLiteral("/examples/complete map.png");
	QString const real_map_path = base_dir + QStringLiteral("/examples/complete map.omap");
	QVERIFY2(QFileInfo::exists(real_image_path), qPrintable(real_image_path));
	QImage const real_image(real_image_path);
	QVERIFY(!real_image.isNull());
	Map real_map;
	auto real_importer = FileFormats.makeImporter(real_map_path, real_map, nullptr);
	QVERIFY(real_importer);
	real_importer->setLoadSymbolsOnly(true);
	QVERIFY(real_importer->doImport());
	RasterObjectExtractor real_extractor(real_image, real_map);
	RasterObjectExtractor::Options real_options;
	real_options.mode = RasterObjectExtractor::Mode::Line;
	real_options.min_line_length = 8.0;
	real_options.max_stroke_width = 20.0;
	result = real_extractor.extract(QPointF(278.5, 600.5), real_options);
	QCOMPARE(result.status, RasterObjectExtractor::Status::Ok);
	QVERIFY(result.color_tolerance > 0.0);
	QCOMPARE(result.paths.size(), std::size_t(1));
	QVERIFY(!result.paths[0].closed);
	QVERIFY2(result.paths[0].points.size() >= 2 && result.paths[0].points.size() <= 20,
	         qPrintable(QStringLiteral("points=%1").arg(result.paths[0].points.size())));
	QVERIFY2(result.pixel_count >= 1500 && result.pixel_count <= 4000,
	         qPrintable(QStringLiteral("pixels=%1").arg(result.pixel_count)));
	// Only the clicked branch of the black network is imported; it spans the
	// long edge from the top to the bottom of the network.
	QRectF line_bounds;
	for (auto const& point : result.paths[0].points)
		rectIncludeSafe(line_bounds, point);
	QVERIFY2(line_bounds.top() < 460.0 && line_bounds.bottom() > 1000.0,
	         qPrintable(QStringLiteral("line bounds %1..%2").arg(line_bounds.top()).arg(line_bounds.bottom())));
	
	// A click on a filled area of the real map is too wide for a line.
	auto area_options = real_options;
	area_options.max_stroke_width = 8.0;
	result = real_extractor.extract(QPointF(844.5, 707.5), area_options);
	QCOMPARE(result.status, RasterObjectExtractor::Status::TooWide);
}

void RasterMapImporterTest::northLineExtractionTest()
{
	// A grey area crossed by magnetic north lines: the region is extracted as
	// a whole, while the underlay image is not changed.
	constexpr int image_width = 400;
	constexpr int image_height = 300;
	QImage image(image_width, image_height, QImage::Format_RGB32);
	image.fill(qRgb(255, 255, 255));
	auto const grey = qRgb(128, 128, 128);
	for (int y = 100; y <= 200; ++y)
	{
		for (int x = 150; x <= 250; ++x)
			image.setPixel(x, y, grey);
	}
	auto const line_color = qRgb(0x21, 0xd1, 0xff);
	for (auto const line_x : { 60, 160, 260, 360 })
	{
		for (int y = 0; y < image_height; ++y)
		{
			for (int x = line_x; x <= line_x + 3; ++x)
				image.setPixel(x, y, line_color);
		}
	}
	QImage const original = image.copy();
	
	Map map;
	auto* grey_color = new MapColor();
	grey_color->setRgb(MapColorRgb(0.5f, 0.5f, 0.5f));
	grey_color->setOpacity(1.0f);
	grey_color->setName(QStringLiteral("grey"));
	map.addColor(grey_color, 0);
	auto* area_symbol = new AreaSymbol();
	area_symbol->setNumberComponent(0, 101);
	area_symbol->setName(QStringLiteral("Grey area"));
	area_symbol->setColor(grey_color);
	map.addSymbol(area_symbol, 0);
	
	RasterObjectExtractor extractor(image, map);
	QVERIFY(image == original);
	
	// A click on the left part of the area extracts the whole area.
	auto result = extractor.extract(QPointF(155.5, 150.5));
	QCOMPARE(result.status, RasterObjectExtractor::Status::Ok);
	QCOMPARE(result.pixel_count, 101 * 101);
	QCOMPARE(result.regions.size(), std::size_t(1));
	QRectF bounds;
	for (auto const& point : result.regions.front().outer.points)
		rectIncludeSafe(bounds, point);
	QVERIFY(qAbs(bounds.left() - 150.0) <= 1.0);
	QVERIFY(qAbs(bounds.top() - 100.0) <= 1.0);
	QVERIFY(qAbs(bounds.right() - 251.0) <= 1.0);
	QVERIFY(qAbs(bounds.bottom() - 201.0) <= 1.0);
	
	// A click on the right part and a click on the north line inside the area
	// give the same region.
	result = extractor.extract(QPointF(245.5, 150.5));
	QCOMPARE(result.status, RasterObjectExtractor::Status::Ok);
	QCOMPARE(result.pixel_count, 101 * 101);
	result = extractor.extract(QPointF(161.5, 150.5));
	QCOMPARE(result.status, RasterObjectExtractor::Status::Ok);
	QCOMPARE(result.pixel_count, 101 * 101);
	
	QVERIFY(image == original);
}

void RasterMapImporterTest::referenceDialogTest()
{

	auto const base_dir = QDir(QString::fromUtf8(MAPPER_TEST_SOURCE_DIR)).absoluteFilePath(QStringLiteral(".."));
	QString const symbol_set_path = base_dir + QStringLiteral("/symbol sets/10000/ISOM 2017-2_10000.omap");
	QVERIFY2(QFileInfo::exists(symbol_set_path), qPrintable(symbol_set_path));
	
	Map map;
	auto importer = FileFormats.makeImporter(symbol_set_path, map, nullptr);
	QVERIFY(importer);
	importer->setLoadSymbolsOnly(true);
	QVERIFY(importer->doImport());
	
	QImage image(120, 90, QImage::Format_RGB32);
	for (int y = 0; y < image.height(); ++y)
	{
		auto* line = reinterpret_cast<QRgb*>(image.scanLine(y));
		for (int x = 0; x < image.width(); ++x)
			line[x] = x < 40 ? qRgb(0, 0, 0) : x < 80 ? qRgb(255, 255, 255) : qRgb(255, 0, 0);
	}
	auto const palette = RasterMapImporter::paletteColors(map);
	QVERIFY(palette.size() > 5);
	auto const suggested = RasterMapImporter::suggestReferences(image, map);
	QVERIFY(suggested.size() >= 2);
	
	// Palette colors are labeled with the number of a representative symbol.
	bool found_water_code = false;
	for (auto const& color : palette)
	{
		if (color.rgb == 0x00ffff)
		{
			QVERIFY2(color.symbol_code.startsWith(QStringLiteral("301")), qPrintable(color.symbol_code));
			QVERIFY2(color.symbol_name.contains(QStringLiteral("water")), qPrintable(color.symbol_name));
			found_water_code = true;
		}
	}
	QVERIFY(found_water_code);
	
	RasterReferenceDialog dialog(image, palette, suggested);
	dialog.show();
	QTest::qWait(100);
	auto* view = dialog.findChild<QWidget*>(QStringLiteral("referenceView"));
	QVERIFY(view);
	auto* pick_button = dialog.findChild<QPushButton*>(QStringLiteral("pickReferenceButton"));
	auto* remove_button = dialog.findChild<QPushButton*>(QStringLiteral("removeReferenceButton"));
	auto* assign_button = dialog.findChild<QPushButton*>(QStringLiteral("assignUnmatchedButton"));
	auto* reset_button = dialog.findChild<QPushButton*>(QStringLiteral("resetReferencesButton"));
	auto* zoom_in = dialog.findChild<QPushButton*>(QStringLiteral("zoomInReferenceButton"));
	auto* zoom_out = dialog.findChild<QPushButton*>(QStringLiteral("zoomOutReferenceButton"));
	QVERIFY(pick_button && remove_button && assign_button && reset_button && zoom_in && zoom_out);
	
	auto const swatches = dialog.findChildren<QAbstractButton*>(QStringLiteral("referenceSwatch"));
	auto const slot_widgets = dialog.findChildren<QAbstractButton*>(QStringLiteral("referenceSlot"));
	QCOMPARE(swatches.size(), palette.size());
	QCOMPARE(slot_widgets.size(), palette.size() * RasterReferenceDialog::slot_count);
	
	auto findSlot = [&slot_widgets](int palette_index, int slot_index) -> QAbstractButton* {
		for (auto* slot : slot_widgets)
		{
			if (slot->property("paletteIndex").toInt() == palette_index
			    && slot->property("slotIndex").toInt() == slot_index)
				return slot;
		}
		return nullptr;
	};
	auto references_found = [&dialog](QRgb sample, QRgb palette_color) {
		for (auto const& reference : dialog.references())
		{
			if ((reference.sample & 0xFFFFFFu) == (sample & 0xFFFFFFu)
			    && (reference.palette_color & 0xFFFFFFu) == (palette_color & 0xFFFFFFu))
				return true;
		}
		return false;
	};
	
	// The image point under the crosshair is actually painted at the center of the view.
	dialog.centerOnPixel(QPoint(100, 45));
	QTest::qWait(50);
	{
		auto const grab = view->grab().toImage();
		QCOMPARE(grab.pixel(grab.width() / 2, grab.height() / 2), qRgb(255, 0, 0));
	}
	// Dragging moves the image together with the mouse, not against it.
	{
		QPointF const start(view->width() / 2.0, view->height() / 2.0);
		QMouseEvent press(QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(view, &press);
		QMouseEvent move(QEvent::MouseMove, start + QPointF(20.0, 0.0), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(view, &move);
		QMouseEvent release(QEvent::MouseButtonRelease, start + QPointF(20.0, 0.0), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
		QApplication::sendEvent(view, &release);
	}
	QVERIFY(dialog.pixelUnderCrosshair().x() < 100);
	QCOMPARE(dialog.pixelUnderCrosshair().y(), 45);
	// The mouse wheel changes the scale without moving the image point under the crosshair.
	dialog.centerOnPixel(QPoint(100, 45));
	{
		QWheelEvent wheel(QPointF(view->width() / 2.0, view->height() / 2.0),
		                  QPointF(view->mapToGlobal(QPoint(view->width() / 2, view->height() / 2))),
		                  QPoint(), QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
		QApplication::sendEvent(view, &wheel);
		QTest::qWait(50);
		QCOMPARE(dialog.pixelUnderCrosshair(), QPoint(100, 45));
		auto const grab = view->grab().toImage();
		QCOMPARE(grab.pixel(grab.width() / 2, grab.height() / 2), qRgb(255, 0, 0));
	}
	
	// The red area matches no palette color and is offered as an unmatched square.
	auto const unmatched = dialog.findChildren<QAbstractButton*>(QStringLiteral("referenceUnmatched"));
	QCOMPARE(unmatched.size(), 1);
	{
		auto const grab = unmatched.first()->grab().toImage();
		QCOMPARE(grab.pixel(grab.width() / 2, grab.height() / 2), qRgb(255, 0, 0));
	}
	auto* target_slot = findSlot(0, 0);
	QVERIFY(target_slot);
	target_slot->click();
	QVERIFY(!assign_button->isEnabled());
	unmatched.first()->click();
	QVERIFY(assign_button->isEnabled());
	assign_button->click();
	QVERIFY(references_found(qRgb(255, 0, 0), palette[0].rgb));
	QCOMPARE(dialog.findChildren<QAbstractButton*>(QStringLiteral("referenceUnmatched")).size(), 0);
	
	// Reset restores the suggested reference colors.
	reset_button->click();
	QCOMPARE(dialog.references().size(), suggested.size());
	QVERIFY(!references_found(qRgb(255, 0, 0), palette[0].rgb));
	QCOMPARE(dialog.findChildren<QAbstractButton*>(QStringLiteral("referenceUnmatched")).size(), 1);
	
	// Select an empty sample square, move a black pixel under the crosshair and pick it.
	int black_palette = -1;
	int sample_palette = -1;
	for (int i = 0; i < palette.size(); ++i)
	{
		if (palette[i].rgb == 0x000000)
			black_palette = i;
		if (palette[i].rgb == 0x00ffff)
			sample_palette = i;
	}
	QVERIFY(black_palette >= 0 && sample_palette >= 0 && black_palette != sample_palette);
	auto* slot = findSlot(sample_palette, RasterReferenceDialog::slot_count - 1);
	QVERIFY(slot);
	slot->click();
	QVERIFY(pick_button->isEnabled());
	dialog.centerOnPixel(QPoint(5, 5));
	QCOMPARE(dialog.pixelUnderCrosshair(), QPoint(5, 5));
	pick_button->click();
	QVERIFY(references_found(qRgb(0, 0, 0), palette[sample_palette].rgb));
	// A sample represents a single palette color only.
	QVERIFY(!references_found(qRgb(0, 0, 0), palette[black_palette].rgb));
	
	// Any corner can be moved under the crosshair, and zooming keeps it there.
	dialog.centerOnPixel(QPoint(119, 89));
	QCOMPARE(dialog.pixelUnderCrosshair(), QPoint(119, 89));
	zoom_in->click();
	QCOMPARE(dialog.pixelUnderCrosshair(), QPoint(119, 89));
	zoom_out->click();
	QCOMPARE(dialog.pixelUnderCrosshair(), QPoint(119, 89));
	
	// Removing clears the selected sample.
	remove_button->click();
	QVERIFY(!references_found(qRgb(0, 0, 0), palette[sample_palette].rgb));
	
	reset_button->click();
	QCOMPARE(dialog.references().size(), suggested.size());
}

void RasterMapImporterTest::referenceColorsTest()
{
	auto const base_dir = QDir(QString::fromUtf8(MAPPER_TEST_SOURCE_DIR)).absoluteFilePath(QStringLiteral(".."));
	QString const symbol_set_path = base_dir + QStringLiteral("/symbol sets/10000/ISOM 2017-2_10000.omap");
	QVERIFY2(QFileInfo::exists(symbol_set_path), qPrintable(symbol_set_path));
	
	Map map;
	auto importer = FileFormats.makeImporter(symbol_set_path, map, nullptr);
	QVERIFY(importer);
	importer->setLoadSymbolsOnly(true);
	QVERIFY(importer->doImport());
	
	// Reference samples override the palette colors: the red region is declared
	// to represent the green palette color, the blue region the blue one.
	QImage image(80, 60, QImage::Format_RGB32);
	for (int y = 0; y < image.height(); ++y)
	{
		auto* line = reinterpret_cast<QRgb*>(image.scanLine(y));
		for (int x = 0; x < image.width(); ++x)
			line[x] = x < 40 ? qRgb(255, 0, 0) : qRgb(0, 0, 255);
	}
	QList<RasterMapImporter::ColorReference> references;
	{
		RasterMapImporter::ColorReference reference;
		reference.sample = qRgb(255, 0, 0);
		reference.palette_color = 0x3dff17;  // Green 100%
		references.append(reference);
		reference.sample = qRgb(0, 0, 255);
		reference.palette_color = 0x00ffff;  // Blue 100%
		references.append(reference);
	}
	RasterMapImporter raster_importer(image, map, 96.0, {}, true, references);
	auto const& colors = raster_importer.colors();
	QCOMPARE(colors.size(), 2);
	for (auto const& color : colors)
	{
		if (color.rgb == 0x3dff17 || color.rgb == 0x00ffff)
			QCOMPARE(color.pixel_count, 40 * 60);
		else
			QFAIL("Unexpected color class");
	}
	
	// Suggestions for an image drawn with exact palette colors map them to themselves.
	QImage exact(80, 60, QImage::Format_RGB32);
	for (int y = 0; y < exact.height(); ++y)
	{
		auto* line = reinterpret_cast<QRgb*>(exact.scanLine(y));
		for (int x = 0; x < exact.width(); ++x)
			line[x] = x < 40 ? qRgb(0, 0, 0) : qRgb(255, 255, 255);
	}
	auto const suggested = RasterMapImporter::suggestReferences(exact, map);
	bool found_black = false;
	bool found_white = false;
	for (auto const& reference : suggested)
	{
		found_black = found_black || (reference.sample == 0x000000u && reference.palette_color == 0x000000u);
		found_white = found_white || (reference.sample == 0xffffffu && reference.palette_color == 0xffffffu);
	}
	QVERIFY(found_black);
	QVERIFY(found_white);
}

void RasterMapImporterTest::isspromReferencePaletteTest()
{
	auto const base_dir = QDir(QString::fromUtf8(MAPPER_TEST_SOURCE_DIR)).absoluteFilePath(QStringLiteral(".."));
	QString const sprint_path = base_dir + QStringLiteral("/symbol sets/4000/ISSprOM 2019_4000.omap");
	QString const sprint_v6_path = base_dir + QStringLiteral("/symbol sets/4000/ISSprOM v6.2024_4000.xmap");
	QString const isom_path = base_dir + QStringLiteral("/symbol sets/10000/ISOM 2017-2_10000.omap");
	QVERIFY2(QFileInfo::exists(sprint_path), qPrintable(sprint_path));
	QVERIFY2(QFileInfo::exists(sprint_v6_path), qPrintable(sprint_v6_path));
	QVERIFY2(QFileInfo::exists(isom_path), qPrintable(isom_path));
	
	auto loadSymbols = [](const QString& path) {
		auto map = std::make_unique<Map>();
		auto importer = FileFormats.makeImporter(path, *map, nullptr);
		if (!importer)
			return std::unique_ptr<Map>();
		importer->setLoadSymbolsOnly(true);
		if (!importer->doImport())
			return std::unique_ptr<Map>();
		return map;
	};
	auto checkPalette = [](const Map& map, const QList<QPair<QString, QRgb>>& expected) {
		auto const palette = RasterMapImporter::referencePalette(map);
		QCOMPARE(palette.size(), expected.size());
		for (int i = 0; i < expected.size(); ++i)
		{
			QCOMPARE(palette[i].symbol_code, expected[i].first);
			QCOMPARE(palette[i].rgb, expected[i].second);
			QVERIFY(!palette[i].symbol_name.isEmpty());
		}
		for (auto const& color : palette)
		{
			if (color.symbol_code == QStringLiteral("301"))
			{
				QVERIFY(color.symbol_name.contains(QStringLiteral("301")));
				QVERIFY(color.symbol_name.contains(QStringLiteral("water")));
			}
		}
	};
	
	// The curated ISSprOM list: colors in display order with their labels.
	// Symbol 411 is not in the ISSprOM 2019 set, so it is omitted. The older
	// template fills the buildings with "Black 60%", so 521 has that color.
	auto sprint = loadSymbols(sprint_path);
	QVERIFY(sprint);
	QList<QPair<QString, QRgb>> const expected = {
		{ QStringLiteral("Black"), 0x000000u },
		{ QStringLiteral("521"), 0x666666u },
		{ QStringLiteral("214"), 0xb2b2b2u },
		{ QStringLiteral("522"), 0xccccccu },
		{ QStringLiteral("101"), 0xd15c00u },
		{ QStringLiteral("301"), 0x4dffffu },
		{ QStringLiteral("302"), 0xb2ffffu },
		{ QStringLiteral("303"), 0x00ffffu },
		{ QStringLiteral("401"), 0xffba36u },
		{ QStringLiteral("403"), 0xffdd9au },
		{ QStringLiteral("406"), 0xc5ffb9u },
		{ QStringLiteral("408"), 0x8bff74u },
		{ QStringLiteral("410"), 0x3dff17u },
		{ QStringLiteral("501.5"), 0xf1c9a9u },
		{ QStringLiteral("501.11"), 0xe8a774u },
		{ QStringLiteral("520"), 0x9eba1du },
		{ QStringLiteral("714"), 0xd293ffu },
		{ QStringLiteral("White"), 0xffffffu },
	};
	checkPalette(*sprint, expected);
	
	// Suggestions only reference the curated colors: the building color of the
	// older template and the water color are suggested, a color far from all
	// palette colors is not.
	QImage blue(40, 40, QImage::Format_RGB32);
	blue.fill(qRgb(0x4d, 0xff, 0xff));
	auto const blue_refs = RasterMapImporter::suggestReferences(blue, *sprint);
	bool found_blue = false;
	for (auto const& reference : blue_refs)
	{
		QCOMPARE(reference.palette_color & 0xFFFFFFu, 0x4dffffu);
		found_blue = found_blue || (reference.sample & 0xFFFFFFu) == 0x4dffffu;
	}
	QVERIFY(found_blue);
	QImage building(40, 40, QImage::Format_RGB32);
	building.fill(qRgb(0x66, 0x66, 0x66));
	auto const building_refs = RasterMapImporter::suggestReferences(building, *sprint);
	bool found_building = false;
	for (auto const& reference : building_refs)
	{
		QCOMPARE(reference.palette_color & 0xFFFFFFu, 0x666666u);
		found_building = found_building || (reference.sample & 0xFFFFFFu) == 0x666666u;
	}
	QVERIFY(found_building);
	QImage red(40, 40, QImage::Format_RGB32);
	red.fill(qRgb(255, 0, 0));
	QVERIFY(RasterMapImporter::suggestReferences(red, *sprint).isEmpty());
	
	// The ISSprOM v6.2024 template has the dark green color, a different
	// color table and symbol numbering for the paved area, and the official
	// screen colors of the IOF specification instead of the colors which
	// Mapper derives from the CMYK values.
	auto sprint_v6 = loadSymbols(sprint_v6_path);
	QVERIFY(sprint_v6);
	QList<QPair<QString, QRgb>> const expected_v6 = {
		{ QStringLiteral("Black"), 0x000000u },
		{ QStringLiteral("521"), 0x9d9d9cu },
		{ QStringLiteral("214"), 0xbcbcbcu },
		{ QStringLiteral("522"), 0xdadadau },
		{ QStringLiteral("101"), 0xd07500u },
		{ QStringLiteral("301"), 0x0bbbefu },
		{ QStringLiteral("302"), 0xbce4fau },
		{ QStringLiteral("303"), 0x009fe3u },
		{ QStringLiteral("401"), 0xfcc246u },
		{ QStringLiteral("403"), 0xffe0a9u },
		{ QStringLiteral("406"), 0xd1e6cau },
		{ QStringLiteral("408"), 0x9bcb90u },
		{ QStringLiteral("410"), 0x31aa47u },
		{ QStringLiteral("411"), 0x00774au },
		{ QStringLiteral("501.0"), 0xf4d5b4u },
		{ QStringLiteral("501.0.1"), 0xeab983u },
		{ QStringLiteral("520"), 0xb1a61bu },
		{ QStringLiteral("714"), 0xd3a4ccu },
		{ QStringLiteral("White"), 0xffffffu },
	};
	checkPalette(*sprint_v6, expected_v6);
	auto const palette_v6 = RasterMapImporter::referencePalette(*sprint_v6);
	QRgb water_rgb = 0;
	for (auto const& color : palette_v6)
	{
		if (color.symbol_code == QStringLiteral("301"))
			water_rgb = color.rgb;
	}
	QVERIFY(water_rgb != 0);
	QImage water(40, 40, QImage::Format_RGB32);
	water.fill(water_rgb);
	auto const water_refs = RasterMapImporter::suggestReferences(water, *sprint_v6);
	bool found_water = false;
	for (auto const& reference : water_refs)
	{
		QCOMPARE(reference.palette_color & 0xFFFFFFu, water_rgb);
		found_water = found_water || (reference.sample & 0xFFFFFFu) == water_rgb;
	}
	QVERIFY(found_water);
	
	// The curated colors know both screen color tables of the symbol sets: the
	// official IOF screen colors and the legacy colors which Mapper derives
	// from the CMYK values.
	QHash<QString, QRgb> official_v6;
	QHash<QString, QRgb> legacy_v6;
	for (auto const& color : palette_v6)
	{
		official_v6.insert(color.symbol_code, color.official_rgb);
		legacy_v6.insert(color.symbol_code, color.legacy_rgb);
	}
	QCOMPARE(official_v6.value(QStringLiteral("303")), 0x009fe3u);
	QCOMPARE(official_v6.value(QStringLiteral("302")), 0xbce4fau);
	QCOMPARE(official_v6.value(QStringLiteral("401")), 0xfcc246u);
	QCOMPARE(official_v6.value(QStringLiteral("521")), 0x9d9d9cu);
	QCOMPARE(official_v6.value(QStringLiteral("301")), 0x0bbbefu);
	QCOMPARE(legacy_v6.value(QStringLiteral("303")), 0x00ffffu);
	QCOMPARE(legacy_v6.value(QStringLiteral("401")), 0xffba36u);
	
	// Rasters are matched to the palette colors whether they were drawn with
	// the official screen colors (the current template) or with the legacy
	// colors (rasters exported by older versions of the application), and an
	// antialiased seam between two areas is not suggested as a color of its own.
	auto const makeTwoAreasImage = [](QRgb left, QRgb right) {
		QImage image(80, 40, QImage::Format_RGB32);
		QRgb const seam = qRgb((qRed(left) + qRed(right)) / 2, (qGreen(left) + qGreen(right)) / 2,
		                       (qBlue(left) + qBlue(right)) / 2);
		for (int y = 0; y < image.height(); ++y)
		{
			auto* line = reinterpret_cast<QRgb*>(image.scanLine(y));
			for (int x = 0; x < image.width(); ++x)
				line[x] = x < 39 ? left : x == 39 ? seam : right;
		}
		return image;
	};
	auto const twoAreasMatch = [&makeTwoAreasImage](const Map& map, QRgb left, QRgb right,
	                                                QRgb expected_left, QRgb expected_right) {
		auto const refs = RasterMapImporter::suggestReferences(makeTwoAreasImage(left, right), map);
		bool found_left = false;
		bool found_right = false;
		bool all_expected = true;
		for (auto const& reference : refs)
		{
			auto const palette_color = reference.palette_color & 0xFFFFFFu;
			if (palette_color != expected_left && palette_color != expected_right)
				all_expected = false;
			found_left = found_left || palette_color == expected_left;
			found_right = found_right || palette_color == expected_right;
		}
		return all_expected && found_left && found_right;
	};
	// Official colors on the official template.
	QVERIFY(twoAreasMatch(*sprint_v6, qRgb(0x00, 0x9f, 0xe3), qRgb(0xfc, 0xc2, 0x46), 0x009fe3u, 0xfcc246u));
	// Legacy colors of older versions on the official template.
	QVERIFY(twoAreasMatch(*sprint_v6, qRgb(0x00, 0xff, 0xff), qRgb(0xff, 0xba, 0x36), 0x009fe3u, 0xfcc246u));
	// Official colors on the legacy template.
	QVERIFY(twoAreasMatch(*sprint, qRgb(0x00, 0x9f, 0xe3), qRgb(0xfc, 0xc2, 0x46), 0x00ffffu, 0xffba36u));
	// Legacy colors on the legacy template.
	QVERIFY(twoAreasMatch(*sprint, qRgb(0x00, 0xff, 0xff), qRgb(0xff, 0xba, 0x36), 0x00ffffu, 0xffba36u));
	
	// Other symbol sets keep the full palette.
	auto isom = loadSymbols(isom_path);
	QVERIFY(isom);
	QCOMPARE(RasterMapImporter::referencePalette(*isom).size(),
	         RasterMapImporter::paletteColors(*isom).size());
}

void RasterMapImporterTest::combinedPartSymbolsTest()
{
	auto const base_dir = QDir(QString::fromUtf8(MAPPER_TEST_SOURCE_DIR)).absoluteFilePath(QStringLiteral(".."));
	auto const loadSymbols = [](const QString& path) {
		auto map = std::make_unique<Map>();
		auto importer = FileFormats.makeImporter(path, *map, nullptr);
		if (!importer)
			return std::unique_ptr<Map>();
		importer->setLoadSymbolsOnly(true);
		if (!importer->doImport())
			return std::unique_ptr<Map>();
		return map;
	};
	auto const paletteHasSymbol = [](const std::vector<RasterAnalysis::PaletteEntry>& palette,
	                                 const QString& code, bool area) {
		for (auto const& entry : palette)
		{
			for (auto const* symbol : area ? entry.area_symbols : entry.line_symbols)
			{
				if (symbol->getNumberAsString() == code)
					return true;
			}
		}
		return false;
	};
	auto const paletteHasAnySymbol = [&paletteHasSymbol](const std::vector<RasterAnalysis::PaletteEntry>& palette,
	                                                     const QString& code) {
		return paletteHasSymbol(palette, code, true) || paletteHasSymbol(palette, code, false);
	};
	
	// 401 Open land is reused as the fill part of 412 Cultivated land. It stays
	// an assignable area symbol and is the default for the yellow color, not the
	// patterned 402 Open land with scattered trees.
	for (auto const& path_suffix : { QStringLiteral("/symbol sets/4000/ISSprOM v6.2024_4000.xmap"),
	                                 QStringLiteral("/symbol sets/4000/ISSprOM 2019_4000.omap") })
	{
		QString path = base_dir;
		path += path_suffix;
		auto map = loadSymbols(path);
		QVERIFY2(map, qPrintable(path));
		std::vector<RasterAnalysis::PaletteEntry> palette;
		RasterAnalysis::buildPalette(*map, palette);
		QVERIFY(paletteHasSymbol(palette, QStringLiteral("401"), true));
		// Sub-symbols of combined symbols are still not offered on their own.
		QVERIFY(!paletteHasAnySymbol(palette, QStringLiteral("521.3")));
		QVERIFY(!paletteHasAnySymbol(palette, QStringLiteral("521.4")));
		
		QImage image(240, 160, QImage::Format_RGB32);
		image.fill(qRgb(255, 255, 255));
		QPainter painter(&image);
		painter.fillRect(20, 20, 200, 120, QColor(0xfc, 0xc2, 0x46));
		painter.end();
		RasterMapImporter raster_importer(image, *map, 96.0);
		const RasterMapImporter::ColorInfo* yellow = nullptr;
		for (auto const& color : raster_importer.colors())
		{
			if (color.rgb == 0xfcc246u || color.rgb == 0xffba36u)
				yellow = &color;
		}
		QVERIFY(yellow);
		QVERIFY(yellow->default_area_symbol);
		QCOMPARE(yellow->default_area_symbol->getNumberAsString(), QStringLiteral("401"));
		QVERIFY(yellow->default_area_symbol->getName().contains(QStringLiteral("Open land")));
	}
	
	// Other templates reuse main symbols as parts of combined symbols too:
	// 301 Lake, 309 Uncrossable marsh and 529 Paved area (ISMTBOM), and
	// 508 Narrow ride (ISOM) are assignable symbols of their colors.
	{
		QString path = base_dir;
		path += QStringLiteral("/symbol sets/10000/ISMTBOM_10000.omap");
		auto map = loadSymbols(path);
		QVERIFY2(map, qPrintable(path));
		std::vector<RasterAnalysis::PaletteEntry> palette;
		RasterAnalysis::buildPalette(*map, palette);
		QVERIFY(paletteHasSymbol(palette, QStringLiteral("301"), true));
		QVERIFY(paletteHasSymbol(palette, QStringLiteral("309"), true));
		QVERIFY(paletteHasSymbol(palette, QStringLiteral("529"), true));
	}
	{
		QString path = base_dir;
		path += QStringLiteral("/symbol sets/10000/ISOM 2017-2_10000.omap");
		auto map = loadSymbols(path);
		QVERIFY2(map, qPrintable(path));
		std::vector<RasterAnalysis::PaletteEntry> palette;
		RasterAnalysis::buildPalette(*map, palette);
		QVERIFY(paletteHasSymbol(palette, QStringLiteral("508"), false));
		QVERIFY(paletteHasSymbol(palette, QStringLiteral("401"), true));
	}
}

void RasterMapImporterTest::progressReportingTest()
{
	auto const base_dir = QDir(QString::fromUtf8(MAPPER_TEST_SOURCE_DIR)).absoluteFilePath(QStringLiteral(".."));
	QString const image_path = base_dir + QStringLiteral("/examples/forest sample.png");
	QString const symbol_set_path = base_dir + QStringLiteral("/symbol sets/10000/ISOM 2017-2_10000.omap");
	QImage const image(image_path);
	QVERIFY(!image.isNull());
	
	Map map;
	auto importer = FileFormats.makeImporter(symbol_set_path, map, nullptr);
	QVERIFY(importer);
	importer->setLoadSymbolsOnly(true);
	QVERIFY(importer->doImport());
	
	int analysis_reports = 0;
	int analysis_last = -1;
	bool analysis_monotonic = true;
	bool analysis_has_messages = false;
	RasterMapImporter raster_importer(image, map, imageDpi(image), [&](int percent, const QString& message) {
		++analysis_reports;
		if (percent < analysis_last)
			analysis_monotonic = false;
		analysis_last = percent;
		if (!message.isEmpty())
			analysis_has_messages = true;
	});
	QVERIFY(analysis_reports >= 3);
	QVERIFY(analysis_monotonic);
	QVERIFY(analysis_has_messages);
	QCOMPARE(analysis_last, 100);
	
	QList<RasterMapImporter::ColorMapping> mappings;
	for (auto const& color : raster_importer.colors())
		mappings.append(defaultMapping(color));
	
	auto templ = std::make_unique<TemplateImage>(image_path, &map);
	QVERIFY(templ->loadTemplateFileImpl());
	auto const template_scale = 25.4 / imageDpi(image);
	templ->setTemplateScaleX(template_scale);
	templ->setTemplateScaleY(template_scale);
	templ->setTemplateShear(0);
	templ->setTemplateRotation(0);
	templ->setTemplatePosition(MapCoord{});
	templ->setTemplateState(Template::Loaded);
	auto* templ_ptr = templ.get();
	map.addTemplate(-1, std::move(templ));
	
	int object_reports = 0;
	int object_last = -1;
	bool object_monotonic = true;
	bool object_has_messages = false;
	auto const count = raster_importer.createObjects(map, *templ_ptr, mappings, [&](int percent, const QString& message) {
		++object_reports;
		if (percent < object_last)
			object_monotonic = false;
		object_last = percent;
		if (!message.isEmpty())
			object_has_messages = true;
	});
	QVERIFY(count > 100);
	QVERIFY(object_reports >= 3);
	QVERIFY(object_monotonic);
	QVERIFY(object_has_messages);
	QCOMPARE(object_last, 100);
}

void RasterMapImporterTest::fullImportLineTest()
{
	// 220 x 140 px at 0.1 mm per pixel.
	QImage image(220, 130, QImage::Format_RGB32);
	image.fill(qRgb(255, 255, 255));
	auto const black = qRgb(0, 0, 0);
	QPainter painter(&image);
	// Straight solid stroke: x 10..100, y 10..11.
	painter.fillRect(QRect(10, 10, 91, 2), black);
	// T junction: horizontal x 10..110, y 30..31; stem x 59..60, y 30..70.
	painter.fillRect(QRect(10, 30, 101, 2), black);
	painter.fillRect(QRect(59, 30, 2, 41), black);
	// Closed ring: x 130..170, y 10..41.
	painter.fillRect(QRect(130, 10, 41, 2), black);
	painter.fillRect(QRect(130, 40, 41, 2), black);
	painter.fillRect(QRect(130, 10, 2, 32), black);
	painter.fillRect(QRect(169, 10, 2, 32), black);
	// Dashed stroke: dashes 10 px, gaps 5 px.
	for (int k = 0; k < 7; ++k)
		painter.fillRect(QRect(10 + 15 * k, 80, 10, 2), black);
	// Stroke with a short tick decoration (0.6 mm): x 10..110, y 110..111.
	painter.fillRect(QRect(10, 110, 101, 2), black);
	painter.fillRect(QRect(39, 104, 2, 7), black);
	painter.end();
	
	Map map;
	auto* black_color = new MapColor();
	black_color->setRgb(MapColorRgb(0.0f, 0.0f, 0.0f));
	black_color->setOpacity(1.0f);
	black_color->setName(QStringLiteral("black"));
	map.addColor(black_color, 0);
	auto* white_color = new MapColor();
	white_color->setRgb(MapColorRgb(1.0f, 1.0f, 1.0f));
	white_color->setOpacity(1.0f);
	white_color->setName(QStringLiteral("white"));
	map.addColor(white_color, 1);
	auto* white_symbol = new AreaSymbol();
	white_symbol->setNumberComponent(0, 999);
	white_symbol->setName(QStringLiteral("White"));
	white_symbol->setColor(white_color);
	map.addSymbol(white_symbol, 0);
	auto* line_symbol = new LineSymbol();
	line_symbol->setNumberComponent(0, 501);
	line_symbol->setNumberComponent(1, 1);
	line_symbol->setName(QStringLiteral("Step or edge of paved area"));
	line_symbol->setLineWidth(0.1);
	line_symbol->setColor(black_color);
	map.addSymbol(line_symbol, 1);
	
	RasterMapImporter raster_importer(image, map, 254.0);
	bool found_black = false;
	for (auto const& color : raster_importer.colors())
	{
		if (color.rgb == 0x000000)
		{
			QVERIFY(color.line_like);
			QCOMPARE(color.default_line_symbol, line_symbol);
			found_black = true;
		}
	}
	QVERIFY(found_black);
	
	QTemporaryDir temp_dir;
	QVERIFY(temp_dir.isValid());
	auto const image_path = temp_dir.filePath(QStringLiteral("lines.png"));
	QVERIFY(image.save(image_path));
	auto templ = std::make_unique<TemplateImage>(image_path, &map);
	QVERIFY(templ->loadTemplateFileImpl());
	auto const template_scale = 25.4 / 254.0;
	templ->setTemplateScaleX(template_scale);
	templ->setTemplateScaleY(template_scale);
	templ->setTemplateShear(0);
	templ->setTemplateRotation(0);
	templ->setTemplatePosition(MapCoord{});
	templ->setTemplateState(Template::Loaded);
	auto* templ_ptr = templ.get();
	map.addTemplate(-1, std::move(templ));
	
	RasterMapImporter::ColorMapping mapping;
	mapping.color = 0x000000;
	mapping.line_symbol = line_symbol;
	QList<RasterMapImporter::ColorMapping> mappings;
	mappings.append(mapping);
	
	auto const count = raster_importer.createObjects(map, *templ_ptr, mappings);
	QVERIFY(count > 0);
	
	struct LineBox
	{
		double left;
		double top;
		double right;
		double bottom;
		bool closed;
		int coordinate_count;
	};
	QList<LineBox> lines;
	auto const* part = map.getCurrentPart();
	for (int i = 0; i < part->getNumObjects(); ++i)
	{
		auto const* object = part->getObject(i);
		if (object->getSymbol() != line_symbol)
			continue;
		auto const* path = object->asPath();
		QVERIFY(path);
		LineBox box{ 1e9, 1e9, -1e9, -1e9, path->parts().front().isClosed(), 0 };
		for (MapCoordVector::size_type ci = 0; ci < path->getCoordinateCount(); ++ci)
		{
			auto const coord = path->getCoordinate(ci);
			if (coord.isClosePoint() || coord.isHolePoint())
				continue;
			++box.coordinate_count;
			auto const pixel = templ_ptr->mapToTemplate(MapCoordF(coord));
			auto const gx = pixel.x() + 0.5 * image.width();
			auto const gy = pixel.y() + 0.5 * image.height();
			box.left = std::min(box.left, gx);
			box.right = std::max(box.right, gx);
			box.top = std::min(box.top, gy);
			box.bottom = std::max(box.bottom, gy);
		}
		lines.append(box);
	}
	auto const inRegion = [&lines](double left, double top, double right, double bottom) {
		QList<LineBox> found;
		for (auto const& box : lines)
		{
			if (box.right >= left && box.left <= right && box.bottom >= top && box.top <= bottom)
				found.append(box);
		}
		return found;
	};
	
	// Straight stroke: one straight segment.
	auto straight = inRegion(8, 8, 102, 13);
	QCOMPARE(straight.size(), 1);
	QVERIFY(!straight[0].closed);
	QCOMPARE(straight[0].coordinate_count, 2);
	QVERIFY(qAbs(straight[0].left - 10.5) < 1.5);
	QVERIFY(qAbs(straight[0].right - 100.5) < 1.5);
	
	// T junction: three separate open lines meeting at the junction.
	auto tee = inRegion(8, 28, 112, 72);
	QCOMPARE(tee.size(), 3);
	int horizontal_arms = 0;
	int vertical_arms = 0;
	for (auto const& box : tee)
	{
		QVERIFY(!box.closed);
		QCOMPARE(box.coordinate_count, 2);
		if (box.bottom - box.top < 2.0)
			++horizontal_arms;
		else if (box.right - box.left < 2.0)
			++vertical_arms;
	}
	QCOMPARE(horizontal_arms, 2);
	QCOMPARE(vertical_arms, 1);
	
	// Closed ring: one closed path following the ring.
	auto ring = inRegion(128, 8, 172, 43);
	QCOMPARE(ring.size(), 1);
	QVERIFY(ring[0].closed);
	QVERIFY(ring[0].coordinate_count >= 4);
	QVERIFY(qAbs(ring[0].left - 130.5) < 1.5);
	QVERIFY(qAbs(ring[0].right - 169.5) < 1.5);
	QVERIFY(qAbs(ring[0].top - 10.5) < 1.5);
	QVERIFY(qAbs(ring[0].bottom - 40.5) < 1.5);
	
	// Dashes: joined by their geometry into one straight line.
	auto dashes = inRegion(8, 78, 112, 84);
	QCOMPARE(dashes.size(), 1);
	QVERIFY(!dashes[0].closed);
	QCOMPARE(dashes[0].coordinate_count, 2);
	QVERIFY(qAbs(dashes[0].left - 10.5) < 2.0);
	QVERIFY(qAbs(dashes[0].right - 109.5) < 2.0);
	
	// The tick is pruned: the stroke is not split at the tick.
	auto ticked = inRegion(8, 102, 112, 115);
	QCOMPARE(ticked.size(), 1);
	QVERIFY(!ticked[0].closed);
	QCOMPARE(ticked[0].coordinate_count, 2);
	QVERIFY(qAbs(ticked[0].left - 10.5) < 1.5);
	QVERIFY(qAbs(ticked[0].right - 110.5) < 1.5);
	QVERIFY(ticked[0].top >= 108.0);
	
	QCOMPARE(lines.size(), 7);
}

void RasterMapImporterTest::fullImportLineSymbolTest()
{
	struct SymbolDef
	{
		int number;
		int sub;
		double width;
		bool dashed;
		int dash;
		int brk;
	};
	auto makeMap = [](const std::vector<SymbolDef>& defs) {
		auto map = std::make_unique<Map>();
		auto* black_color = new MapColor();
		black_color->setRgb(MapColorRgb(0.0f, 0.0f, 0.0f));
		black_color->setOpacity(1.0f);
		black_color->setName(QStringLiteral("black"));
		map->addColor(black_color, 0);
		auto* white_color = new MapColor();
		white_color->setRgb(MapColorRgb(1.0f, 1.0f, 1.0f));
		white_color->setOpacity(1.0f);
		white_color->setName(QStringLiteral("white"));
		map->addColor(white_color, 1);
		auto* white_symbol = new AreaSymbol();
		white_symbol->setNumberComponent(0, 999);
		white_symbol->setName(QStringLiteral("White"));
		white_symbol->setColor(white_color);
		map->addSymbol(white_symbol, 0);
		int index = 1;
		for (auto const& def : defs)
		{
			auto* symbol = new LineSymbol();
			symbol->setNumberComponent(0, def.number);
			symbol->setNumberComponent(1, def.sub);
			symbol->setName(QStringLiteral("Line %1").arg(def.number));
			symbol->setLineWidth(def.width);
			symbol->setColor(black_color);
			symbol->setDashed(def.dashed);
			if (def.dashed)
			{
				symbol->setDashLength(def.dash);
				symbol->setBreakLength(def.brk);
			}
			map->addSymbol(symbol, index++);
		}
		return map;
	};
	auto blackColor = [](const Map& map, const RasterMapImporter& importer) {
		Q_UNUSED(map)
		for (auto const& color : importer.colors())
		{
			if (color.rgb == 0x000000)
				return &color;
		}
		return static_cast<const RasterMapImporter::ColorInfo*>(nullptr);
	};
	
	auto const footpath = SymbolDef{ 505, -1, 0.1, false, 0, 0 };
	auto const track = SymbolDef{ 507, -1, 0.1, false, 0, 0 };
	auto const dashed_path = SymbolDef{ 506, -1, 0.27, true, 1500, 400 };
	auto const step = SymbolDef{ 501, 1, 0.1, false, 0, 0 };
	
	// Solid strokes of 2 px (0.2 mm): the two thin solid symbols tie, so the
	// generic line symbol is used instead of a wrong guess.
	QImage solid_image(160, 40, QImage::Format_RGB32);
	solid_image.fill(qRgb(255, 255, 255));
	QPainter solid_painter(&solid_image);
	solid_painter.fillRect(QRect(10, 10, 141, 2), qRgb(0, 0, 0));
	solid_painter.fillRect(QRect(10, 25, 141, 2), qRgb(0, 0, 0));
	solid_painter.end();
	{
		auto map = makeMap({ footpath, track, dashed_path, step });
		RasterMapImporter importer(solid_image, *map, 254.0);
		auto const* info = blackColor(*map, importer);
		QVERIFY(info);
		QVERIFY(info->line_like);
		QVERIFY(info->default_line_symbol);
		QCOMPARE(info->default_line_symbol->getNumberComponent(0), 501);
		QCOMPARE(info->default_line_symbol->getNumberComponent(1), 1);
	}
	// Without the generic line symbol the best candidate is used.
	{
		auto map = makeMap({ footpath, track, dashed_path });
		RasterMapImporter importer(solid_image, *map, 254.0);
		auto const* info = blackColor(*map, importer);
		QVERIFY(info);
		QVERIFY(info->default_line_symbol);
		auto const number = info->default_line_symbol->getNumberComponent(0);
		QVERIFY2(number == 505 || number == 507, qPrintable(QString::number(number)));
	}
	// A single clearly better candidate wins.
	{
		auto map = makeMap({ footpath, dashed_path, step });
		RasterMapImporter importer(solid_image, *map, 254.0);
		auto const* info = blackColor(*map, importer);
		QVERIFY(info);
		QVERIFY(info->default_line_symbol);
		QCOMPARE(info->default_line_symbol->getNumberComponent(0), 505);
	}
	
	// Dashed strokes of 3 px (0.3 mm), dashes 15 px and gaps 4 px: the dashed
	// symbol matches clearly and is not replaced by the generic line symbol.
	QImage dashed_image(160, 40, QImage::Format_RGB32);
	dashed_image.fill(qRgb(255, 255, 255));
	QPainter dashed_painter(&dashed_image);
	for (int k = 0; k < 7; ++k)
		dashed_painter.fillRect(QRect(10 + 19 * k, 20, 15, 3), qRgb(0, 0, 0));
	dashed_painter.end();
	{
		auto map = makeMap({ footpath, track, dashed_path, step });
		RasterMapImporter importer(dashed_image, *map, 254.0);
		auto const* info = blackColor(*map, importer);
		QVERIFY(info);
		QVERIFY(info->line_like);
		QVERIFY(info->default_line_symbol);
		QCOMPARE(info->default_line_symbol->getNumberComponent(0), 506);
	}
}

void RasterMapImporterTest::fullImportFootprintTest()
{
	// 240 x 120 px at 0.1 mm per pixel. The fill color has an area symbol and
	// a "minimum width" (footprint) line symbol which shares the fill color,
	// like the area 520 and the line 509.1.3 of ISSprOM v6.
	QImage image(240, 120, QImage::Format_RGB32);
	image.fill(qRgb(255, 255, 255));
	auto const fill = qRgb(0x9e, 0xba, 0x1d);
	{
		QPainter painter(&image);
		// A 1.4 mm wide band (which looks like a 1.35 mm stroke) and a block.
		painter.fillRect(QRect(10, 20, 200, 14), fill);
		painter.fillRect(QRect(20, 64, 60, 40), fill);
	}
	
	Map map;
	auto* fill_color = new MapColor();
	fill_color->setRgb(MapColorRgb(QColor(0x9e, 0xba, 0x1d)));
	fill_color->setOpacity(1.0f);
	fill_color->setName(QStringLiteral("fill"));
	map.addColor(fill_color, 0);
	auto* white_color = new MapColor();
	white_color->setRgb(MapColorRgb(1.0f, 1.0f, 1.0f));
	white_color->setOpacity(1.0f);
	white_color->setName(QStringLiteral("white"));
	map.addColor(white_color, 1);
	auto* white_symbol = new AreaSymbol();
	white_symbol->setNumberComponent(0, 999);
	white_symbol->setName(QStringLiteral("White"));
	white_symbol->setColor(white_color);
	map.addSymbol(white_symbol, 0);
	auto* area_symbol = new AreaSymbol();
	area_symbol->setNumberComponent(0, 520);
	area_symbol->setName(QStringLiteral("Area that shall not be entered"));
	area_symbol->setColor(fill_color);
	map.addSymbol(area_symbol, 1);
	auto* footprint_symbol = new LineSymbol();
	footprint_symbol->setNumberComponent(0, 509);
	footprint_symbol->setNumberComponent(1, 1);
	footprint_symbol->setNumberComponent(2, 3);
	footprint_symbol->setName(QStringLiteral("Railway, Area that shall not be entered, minimum width"));
	footprint_symbol->setLineWidth(1.35);
	footprint_symbol->setColor(fill_color);
	map.addSymbol(footprint_symbol, 2);
	
	RasterMapImporter raster_importer(image, map, 254.0);
	bool found_fill = false;
	for (auto const& color : raster_importer.colors())
	{
		if (color.rgb == 0x9eba1d)
		{
			QVERIFY(color.area_like);
			QVERIFY(!color.line_like);
			QCOMPARE(color.default_area_symbol, area_symbol);
			QVERIFY(!color.default_line_symbol);
			found_fill = true;
		}
	}
	QVERIFY(found_fill);
	
	QTemporaryDir temp_dir;
	QVERIFY(temp_dir.isValid());
	auto const image_path = temp_dir.filePath(QStringLiteral("footprint.png"));
	QVERIFY(image.save(image_path));
	auto* templ_ptr = addImageTemplate(image_path, map, 254.0);
	QVERIFY(templ_ptr);
	
	// Even when the footprint symbol is assigned to the color explicitly, the
	// pixels of the color are areas: no line objects are created.
	RasterMapImporter::ColorMapping mapping;
	mapping.color = 0x9eba1d;
	mapping.area_symbol = area_symbol;
	mapping.line_symbol = footprint_symbol;
	QList<RasterMapImporter::ColorMapping> mappings;
	mappings.append(mapping);
	
	auto const count = raster_importer.createObjects(map, *templ_ptr, mappings);
	QVERIFY(count > 0);
	int area_objects = 0;
	int line_objects = 0;
	auto const* part = map.getCurrentPart();
	for (int i = 0; i < part->getNumObjects(); ++i)
	{
		auto const* object = part->getObject(i);
		if (object->getSymbol() == area_symbol)
			++area_objects;
		else if (object->getSymbol() == footprint_symbol)
			++line_objects;
	}
	QVERIFY(area_objects > 0);
	QCOMPARE(line_objects, 0);
	QCOMPARE(area_objects, count);
}

void RasterMapImporterTest::fullImportLineClusterTest()
{
	// 240 x 140 px at 0.1 mm per pixel.
	QImage image(240, 140, QImage::Format_RGB32);
	image.fill(qRgb(255, 255, 255));
	auto const black = qRgb(0, 0, 0);
	{
		QPainter painter(&image);
		// Solid stroke: x 10..110, y 10..11 (2 px = 0.2 mm).
		painter.fillRect(QRect(10, 10, 101, 2), black);
		// Dashed line: dashes 15 px, gaps 4 px, 3 px wide (0.3 mm).
		for (int k = 0; k < 7; ++k)
			painter.fillRect(QRect(10 + 19 * k, 40, 15, 3), black);
		// Fence: 0.5 mm main line with 0.8 mm ticks every 38 px (3.8 mm).
		painter.fillRect(QRect(10, 100, 201, 5), black);
		for (auto const tick_x : { 40, 78, 116, 154, 192 })
			painter.fillRect(QRect(tick_x, 93, 3, 9), black);
	}
	
	Map map;
	auto* black_color = new MapColor();
	black_color->setRgb(MapColorRgb(0.0f, 0.0f, 0.0f));
	black_color->setOpacity(1.0f);
	black_color->setName(QStringLiteral("black"));
	map.addColor(black_color, 0);
	auto* white_color = new MapColor();
	white_color->setRgb(MapColorRgb(1.0f, 1.0f, 1.0f));
	white_color->setOpacity(1.0f);
	white_color->setName(QStringLiteral("white"));
	map.addColor(white_color, 1);
	auto* white_symbol = new AreaSymbol();
	white_symbol->setNumberComponent(0, 999);
	white_symbol->setName(QStringLiteral("White"));
	white_symbol->setColor(white_color);
	map.addSymbol(white_symbol, 0);
	auto* step_symbol = new LineSymbol();
	step_symbol->setNumberComponent(0, 501);
	step_symbol->setNumberComponent(1, 1);
	step_symbol->setName(QStringLiteral("Step or edge of paved area"));
	step_symbol->setLineWidth(0.1);
	step_symbol->setColor(black_color);
	map.addSymbol(step_symbol, 1);
	auto* path_symbol = new LineSymbol();
	path_symbol->setNumberComponent(0, 506);
	path_symbol->setName(QStringLiteral("Small unpaved footpath or track"));
	path_symbol->setLineWidth(0.27);
	path_symbol->setColor(black_color);
	path_symbol->setDashed(true);
	path_symbol->setDashLength(1500);
	path_symbol->setBreakLength(370);
	map.addSymbol(path_symbol, 2);
	auto* fence_symbol = new LineSymbol();
	fence_symbol->setNumberComponent(0, 518);
	fence_symbol->setName(QStringLiteral("Uncrossable fence or railing"));
	fence_symbol->setLineWidth(0.40);
	fence_symbol->setColor(black_color);
	fence_symbol->setSegmentLength(3750);
	fence_symbol->setMidSymbol(new PointSymbol());
	map.addSymbol(fence_symbol, 3);
	
	RasterMapImporter raster_importer(image, map, 254.0);
	QList<RasterMapImporter::ColorMapping> mappings;
	for (auto const& color : raster_importer.colors())
		mappings.append(defaultMapping(color));
	
	QTemporaryDir temp_dir;
	QVERIFY(temp_dir.isValid());
	auto const image_path = temp_dir.filePath(QStringLiteral("clusters.png"));
	QVERIFY(image.save(image_path));
	auto* templ_ptr = addImageTemplate(image_path, map, 254.0);
	QVERIFY(templ_ptr);
	
	auto const count = raster_importer.createObjects(map, *templ_ptr, mappings);
	QVERIFY(count > 0);
	
	struct LineBox
	{
		double left;
		double top;
		double right;
		double bottom;
		bool closed;
		int coordinate_count;
		const Symbol* symbol;
	};
	QList<LineBox> lines;
	auto const* part = map.getCurrentPart();
	for (int i = 0; i < part->getNumObjects(); ++i)
	{
		auto const* object = part->getObject(i);
		auto const* symbol = object->getSymbol();
		if (!symbol->getContainedTypes().testFlag(Symbol::Line))
			continue;
		auto const* path = object->asPath();
		QVERIFY(path);
		LineBox box{ 1e9, 1e9, -1e9, -1e9, path->parts().front().isClosed(), 0, symbol };
		for (MapCoordVector::size_type ci = 0; ci < path->getCoordinateCount(); ++ci)
		{
			auto const coord = path->getCoordinate(ci);
			if (coord.isClosePoint() || coord.isHolePoint())
				continue;
			++box.coordinate_count;
			auto const pixel = templ_ptr->mapToTemplate(MapCoordF(coord));
			auto const gx = pixel.x() + 0.5 * image.width();
			auto const gy = pixel.y() + 0.5 * image.height();
			box.left = std::min(box.left, gx);
			box.right = std::max(box.right, gx);
			box.top = std::min(box.top, gy);
			box.bottom = std::max(box.bottom, gy);
		}
		lines.append(box);
	}
	auto const inRegion = [&lines](double left, double top, double right, double bottom) {
		QList<LineBox> found;
		for (auto const& box : lines)
		{
			if (box.right >= left && box.left <= right && box.bottom >= top && box.top <= bottom)
				found.append(box);
		}
		return found;
	};
	
	// The solid stroke is an uncertain cluster: the generic line symbol.
	auto solid = inRegion(8, 8, 112, 14);
	QCOMPARE(solid.size(), 1);
	QCOMPARE(solid[0].symbol, step_symbol);
	QVERIFY(qAbs(solid[0].left - 10.5) < 1.5);
	QVERIFY(qAbs(solid[0].right - 110.5) < 1.5);
	
	// The dashes form a dashed cluster: the dashed symbol, joined into one line.
	auto dashes = inRegion(8, 38, 142, 45);
	QCOMPARE(dashes.size(), 1);
	QCOMPARE(dashes[0].symbol, path_symbol);
	QVERIFY(!dashes[0].closed);
	QCOMPARE(dashes[0].coordinate_count, 2);
	QVERIFY(qAbs(dashes[0].left - 10.5) < 2.0);
	QVERIFY(qAbs(dashes[0].right - 138.5) < 2.0);
	
	// The ticked line is a decorated cluster: the fence symbol, ticks removed.
	auto fence = inRegion(8, 92, 212, 106);
	QCOMPARE(fence.size(), 1);
	QCOMPARE(fence[0].symbol, fence_symbol);
	QVERIFY(!fence[0].closed);
	QCOMPARE(fence[0].coordinate_count, 2);
	QVERIFY2(qAbs(fence[0].left - 10.5) < 1.5, qPrintable(QStringLiteral("fence left %1").arg(fence[0].left)));
	QVERIFY2(qAbs(fence[0].right - 210.5) < 1.5, qPrintable(QStringLiteral("fence right %1 top %2 bottom %3 coords %4").arg(fence[0].right).arg(fence[0].top).arg(fence[0].bottom).arg(fence[0].coordinate_count)));
	QVERIFY(fence[0].top >= 100.0);
	
	QCOMPARE(lines.size(), 3);
}

void RasterMapImporterTest::fullImportLineFallbackTest()
{
	QImage image(160, 80, QImage::Format_RGB32);
	image.fill(qRgb(255, 255, 255));
	{
		QPainter painter(&image);
		painter.fillRect(QRect(10, 20, 141, 3), qRgb(0, 0, 0));
		painter.fillRect(QRect(10, 50, 141, 3), qRgb(0, 0, 0));
	}
	auto makeMap = [](bool with_generic) {
		auto map = std::make_unique<Map>();
		auto* black_color = new MapColor();
		black_color->setRgb(MapColorRgb(0.0f, 0.0f, 0.0f));
		black_color->setOpacity(1.0f);
		black_color->setName(QStringLiteral("black"));
		map->addColor(black_color, 0);
		auto* white_color = new MapColor();
		white_color->setRgb(MapColorRgb(1.0f, 1.0f, 1.0f));
		white_color->setOpacity(1.0f);
		white_color->setName(QStringLiteral("white"));
		map->addColor(white_color, 1);
		auto* white_symbol = new AreaSymbol();
		white_symbol->setNumberComponent(0, 999);
		white_symbol->setName(QStringLiteral("White"));
		white_symbol->setColor(white_color);
		map->addSymbol(white_symbol, 0);
		int index = 1;
		auto addLine = [&map, black_color, &index](int number, int sub) {
			auto* symbol = new LineSymbol();
			symbol->setNumberComponent(0, number);
			if (sub > 0)
				symbol->setNumberComponent(1, sub);
			symbol->setName(QStringLiteral("Line %1").arg(number));
			symbol->setLineWidth(0.1);
			symbol->setColor(black_color);
			map->addSymbol(symbol, index++);
		};
		if (with_generic)
			addLine(501, 1);
		addLine(505, 0);
		addLine(507, 0);
		return map;
	};
	auto run = [&image](Map& map) {
		QTemporaryDir temp_dir;
		if (!temp_dir.isValid())
			return QStringList{};
		auto const image_path = temp_dir.filePath(QStringLiteral("fallback.png"));
		if (!image.save(image_path))
			return QStringList{};
		RasterMapImporter raster_importer(image, map, 254.0);
		QList<RasterMapImporter::ColorMapping> mappings;
		for (auto const& color : raster_importer.colors())
			mappings.append(defaultMapping(color));
		auto* templ_ptr = addImageTemplate(image_path, map, 254.0);
		if (!templ_ptr)
			return QStringList{};
		raster_importer.createObjects(map, *templ_ptr, mappings);
		QStringList symbols;
		auto const* part = map.getCurrentPart();
		for (int i = 0; i < part->getNumObjects(); ++i)
		{
			auto const* symbol = part->getObject(i)->getSymbol();
			if (symbol->getContainedTypes().testFlag(Symbol::Line) && !symbols.contains(symbol->getNumberAsString()))
				symbols.append(symbol->getNumberAsString());
		}
		symbols.sort();
		return symbols;
	};
	
	// The solid strokes of 0.3 mm match three solid symbols of 0.1 mm equally:
	// the generic line symbol breaks the tie.
	{
		auto map = makeMap(true);
		QCOMPARE(run(*map), QStringList{ QStringLiteral("501.1") });
	}
	// Without the generic line symbol the best candidate is used.
	{
		auto map = makeMap(false);
		QCOMPARE(run(*map), QStringList{ QStringLiteral("505") });
	}
}

QTEST_MAIN(RasterMapImporterTest)
