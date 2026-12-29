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

#include "import/raster_import_dialog.h"

#include <cmath>
#include <memory>

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QIntValidator>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QListWidgetItem>
#include <QMessageBox>
#include <QPixmap>
#include <QPushButton>
#include <QRadioButton>
#include <QRegExp>
#include <QSettings>
#include <QStringList>
#include <QVBoxLayout>
#include <QVariant>

#include "core/map.h"
#include "core/symbols/symbol.h"
#include "fileformats/file_format.h"
#include "fileformats/file_format_registry.h"
#include "fileformats/file_import_export.h"
#include "gui/file_dialog.h"
#include "import/raster_import_progress.h"
#include "import/raster_reference_dialog.h"
#include "templates/template.h"
#include "templates/template_image.h"


namespace OpenOrienteering {

namespace {

std::unique_ptr<TemplateImage> createImageTemplate(const QString& path, Map& map, double dpi, QString* error)
{
	auto temp = std::make_unique<TemplateImage>(path, &map);
	if (!temp->loadTemplateFileImpl())
	{
		if (error)
			*error = temp->errorString();
		return nullptr;
	}
	auto const template_scale = 25.4 / dpi;
	temp->setTemplateScaleX(template_scale);
	temp->setTemplateScaleY(template_scale);
	temp->setTemplateShear(0);
	temp->setTemplateRotation(0);
	temp->setTemplatePosition(MapCoord{});
	temp->setTemplateState(Template::Loaded);
	return temp;
}

}  // namespace


RasterImportDialog::RasterImportDialog(QWidget* parent)
: RasterImportDialog(Mode::FullImport, parent)
{
	// nothing else
}

RasterImportDialog::RasterImportDialog(Mode mode, QWidget* parent)
: QDialog(parent, Qt::WindowSystemMenuHint | Qt::WindowTitleHint)
, dialog_mode(mode)
{
	setWindowTitle(dialog_mode == Mode::UnderlayOnly ? tr("Create map from image") : tr("Import raster map"));
	
	// Image, scale, symbol set, resolution
	auto* setup_page = new QWidget(this);
	auto* setup_layout = new QVBoxLayout(setup_page);
	
	intro_label = new QLabel(tr("The selected image will be added as a template (underlay). "
	                            "Its colors are matched to the selected symbol set and converted to map objects."), setup_page);
	intro_label->setWordWrap(true);
	if (dialog_mode == Mode::UnderlayOnly)
	{
		intro_label->setText(tr("The selected image will be added as a template (underlay) of the new map. "
		                        "The map objects are not created automatically: add them later, e.g. with the "
		                        "Import objects tool or by drawing them."));
	}
	setup_layout->addWidget(intro_label);
	
	auto* form_layout = new QFormLayout();
	
	auto* image_layout = new QHBoxLayout();
	image_edit = new QLineEdit(setup_page);
	image_edit->setObjectName(QStringLiteral("imageEdit"));
	image_edit->setPlaceholderText(tr("Select a raster image..."));
	browse_button = new QPushButton(tr("Browse..."), setup_page);
	image_layout->addWidget(image_edit, 1);
	image_layout->addWidget(browse_button);
	form_layout->addRow(tr("Image:"), image_layout);
	
	preview_label = new QLabel(setup_page);
	preview_label->setMinimumHeight(160);
	preview_label->setAlignment(Qt::AlignCenter);
	preview_label->setFrameShape(QFrame::StyledPanel);
	preview_label->setText(tr("No image selected"));
	form_layout->addRow(QLatin1String(""), preview_label);
	
	auto* dpi_row = new QHBoxLayout();
	dpi_radio = new QRadioButton(tr("Image resolution:"), setup_page);
	dpi_radio->setObjectName(QStringLiteral("dpiRadio"));
	dpi_radio->setChecked(true);
	dpi_spin = new QDoubleSpinBox(setup_page);
	dpi_spin->setObjectName(QStringLiteral("dpiSpin"));
	dpi_spin->setRange(1.0, 100000.0);
	dpi_spin->setDecimals(2);
	dpi_spin->setValue(300.0);
	dpi_spin->setSuffix(tr(" dpi"));
	dpi_spin->setToolTip(tr("Resolution of the image on the map paper. "
	                        "This determines how large the image (and the resulting map) will be."));
	dpi_row->addWidget(dpi_radio);
	dpi_row->addWidget(dpi_spin);
	dpi_row->addStretch(1);
	form_layout->addRow(dpi_row);
	
	auto* paper_row = new QHBoxLayout();
	paper_radio = new QRadioButton(tr("Paper size:"), setup_page);
	paper_radio->setObjectName(QStringLiteral("paperRadio"));
	width_spin = new QDoubleSpinBox(setup_page);
	width_spin->setObjectName(QStringLiteral("widthSpin"));
	width_spin->setRange(1.0, 100000.0);
	width_spin->setDecimals(2);
	width_spin->setValue(100.0);
	width_spin->setSuffix(tr(" mm"));
	width_spin->setToolTip(tr("Width of the image on the map paper."));
	height_spin = new QDoubleSpinBox(setup_page);
	height_spin->setObjectName(QStringLiteral("heightSpin"));
	height_spin->setRange(1.0, 100000.0);
	height_spin->setDecimals(2);
	height_spin->setValue(100.0);
	height_spin->setSuffix(tr(" mm"));
	height_spin->setToolTip(tr("Height of the image on the map paper. "
	                           "It is adjusted to the image aspect ratio."));
	paper_dpi_label = new QLabel(setup_page);
	paper_dpi_label->setObjectName(QStringLiteral("paperDpiLabel"));
	paper_row->addWidget(paper_radio);
	paper_row->addWidget(width_spin);
	paper_row->addWidget(new QLabel(QStringLiteral("\u00D7"), setup_page));
	paper_row->addWidget(height_spin);
	paper_row->addWidget(paper_dpi_label);
	paper_row->addStretch(1);
	form_layout->addRow(paper_row);
	
	scale_combo = new QComboBox(setup_page);
	scale_combo->setObjectName(QStringLiteral("scaleCombo"));
	scale_combo->setEditable(true);
	scale_combo->setValidator(new QIntValidator(1, 9999999, scale_combo));
	form_layout->addRow(tr("Map scale:  1 :"), scale_combo);
	
	setup_layout->addLayout(form_layout);
	
	setup_layout->addWidget(new QLabel(tr("Symbol sets:"), setup_page));
	
	symbol_set_list = new QListWidget(setup_page);
	symbol_set_list->setObjectName(QStringLiteral("symbolSetList"));
	symbol_set_list->setMinimumHeight(120);
	setup_layout->addWidget(symbol_set_list, 1);
	
	symbol_set_matching = new QCheckBox(tr("Only show symbol sets matching the selected scale"), setup_page);
	setup_layout->addWidget(symbol_set_matching);
	
	remove_north_lines_check = new QCheckBox(tr("Remove magnetic north lines"), setup_page);
	remove_north_lines_check->setObjectName(QStringLiteral("removeNorthLinesCheck"));
	remove_north_lines_check->setChecked(true);
	remove_north_lines_check->setToolTip(tr("Detects evenly spaced north lines (and north arrow markers) crossing the map "
	                                        "and replaces their pixels with the surrounding map colors, so that the "
	                                        "areas are not split by them. The map's own north lines can be added later."));
	setup_layout->addWidget(remove_north_lines_check);
	
	import_objects_check = new QCheckBox(tr("Import map objects automatically"), setup_page);
	import_objects_check->setObjectName(QStringLiteral("importObjectsCheck"));
	import_objects_check->setChecked(true);
	import_objects_check->setToolTip(tr("Match the image colors to the symbol set and convert the image regions to map "
	                                    "objects automatically. When unchecked, only the template (underlay) is added, "
	                                    "and objects can be imported individually later."));
	setup_layout->addWidget(import_objects_check);
	
	auto* setup_buttons = new QHBoxLayout();
	auto* cancel_button = new QPushButton(tr("Cancel"), setup_page);
	analyze_button = new QPushButton(tr("Analyze"), setup_page);
	analyze_button->setObjectName(QStringLiteral("analyzeButton"));
	analyze_button->setDefault(true);
	setup_buttons->addStretch(1);
	setup_buttons->addWidget(cancel_button);
	setup_buttons->addWidget(analyze_button);
	setup_layout->addLayout(setup_buttons);
	
	auto* main_layout = new QVBoxLayout(this);
	main_layout->addWidget(setup_page);
	setLayout(main_layout);
	
	loadSymbolSetMap();
	for (auto const& item : symbol_set_map)
	{
		if (item.first.toInt() != 0)
			scale_combo->addItem(item.first);
	}
	
	QSettings settings;
	settings.beginGroup(QStringLiteral("NewMapDialog"));
	auto const default_scale = settings.value(QStringLiteral("DefaultScale"), QVariant(10000)).toString();
	auto const matching = settings.value(QStringLiteral("OnlyMatchingSymbolSets"), QVariant(true)).toBool();
	auto const remove_north_lines = settings.value(QStringLiteral("RemoveNorthLines"), QVariant(true)).toBool();
	auto const import_objects = settings.value(QStringLiteral("ImportMapObjects"), QVariant(true)).toBool();
	settings.endGroup();
	scale_combo->setEditText(default_scale);
	symbol_set_matching->setChecked(matching);
	remove_north_lines_check->setChecked(remove_north_lines);
	import_objects_check->setChecked(dialog_mode == Mode::FullImport && import_objects);
	if (dialog_mode == Mode::UnderlayOnly)
	{
		import_objects_check->setVisible(false);
		remove_north_lines_check->setVisible(false);
	}
	
	updateImportMode();
	updateSymbolSetList();
	updateImagePreview();
	
	connect(browse_button, &QPushButton::clicked, this, &RasterImportDialog::browseImage);
	connect(image_edit, &QLineEdit::editingFinished, this, &RasterImportDialog::updateImagePreview);
	connect(dpi_radio, &QRadioButton::toggled, this, &RasterImportDialog::updateSizeMode);
	connect(paper_radio, &QRadioButton::toggled, this, &RasterImportDialog::updateSizeMode);
	connect(width_spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &RasterImportDialog::updatePaperWidth);
	connect(height_spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &RasterImportDialog::updatePaperHeight);
	connect(dpi_spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double dpi) {
		if (updating_paper_size || preview_image.isNull() || dpi <= 0.0)
			return;
		updating_paper_size = true;
		width_spin->setValue(preview_image.width() * 25.4 / dpi);
		height_spin->setValue(preview_image.height() * 25.4 / dpi);
		updating_paper_size = false;
	});
	connect(scale_combo, &QComboBox::editTextChanged, this, &RasterImportDialog::updateSymbolSetList);
	connect(symbol_set_list, &QListWidget::itemDoubleClicked, this, &RasterImportDialog::symbolSetDoubleClicked);
	connect(symbol_set_matching, &QCheckBox::stateChanged, this, &RasterImportDialog::updateSymbolSetList);
	connect(import_objects_check, &QCheckBox::toggled, this, &RasterImportDialog::updateImportMode);
	connect(analyze_button, &QPushButton::clicked, this, &RasterImportDialog::analyzeClicked);
	connect(cancel_button, &QPushButton::clicked, this, &QDialog::reject);
}

RasterImportDialog::~RasterImportDialog() = default;

void RasterImportDialog::updateImportMode()
{
	auto const import_objects = import_objects_check->isChecked();
	if (dialog_mode == Mode::FullImport)
		remove_north_lines_check->setVisible(import_objects);
	analyze_button->setText(import_objects ? tr("Analyze") : tr("Create map"));
}

void RasterImportDialog::saveSettings() const
{
	QSettings settings;
	settings.beginGroup(QStringLiteral("NewMapDialog"));
	settings.setValue(QStringLiteral("DefaultScale"), scale_combo->currentText().toUInt());
	settings.setValue(QStringLiteral("OnlyMatchingSymbolSets"), symbol_set_matching->isChecked());
	settings.setValue(QStringLiteral("RemoveNorthLines"), remove_north_lines_check->isChecked());
	if (dialog_mode == Mode::FullImport)
		settings.setValue(QStringLiteral("ImportMapObjects"), import_objects_check->isChecked());
	settings.endGroup();
}

std::unique_ptr<Map> RasterImportDialog::takeMap()
{
	return std::move(map);
}

QImage RasterImportDialog::image() const
{
	return source_image;
}

double RasterImportDialog::dpi() const
{
	return image_dpi;
}

void RasterImportDialog::browseImage()
{
	QString pattern;
	for (auto const& extension : TemplateImage::supportedExtensions())
	{
		pattern += QLatin1String(" *.");
		pattern += QString::fromLatin1(extension);
	}
	pattern.remove(0, 1);
	
	QSettings settings;
	auto const directory = settings.value(QStringLiteral("templateFileDirectory"), QDir::homePath()).toString();
	auto const path = FileDialog::getOpenFileName(
	    this, tr("Select raster map image"), directory,
	    tr("Image files") + QLatin1String(" (") + pattern + QLatin1String(");;") + tr("All files") + QLatin1String(" (*.*)"));
	if (path.isEmpty())
		return;
	
	auto const canonical = QFileInfo(path).canonicalFilePath();
	auto const selected = canonical.isEmpty() ? path : canonical;
	settings.setValue(QStringLiteral("templateFileDirectory"), QFileInfo(selected).canonicalPath());
	image_edit->setText(selected);
	updateImagePreview();
}

void RasterImportDialog::updateImagePreview()
{
	auto const path = image_edit->text().trimmed();
	if (path == preview_path && !preview_image.isNull())
		return;
	preview_path = path;
	
	if (path.isEmpty())
	{
		preview_image = QImage();
		preview_label->setPixmap(QPixmap());
		preview_label->setText(tr("No image selected"));
		paper_radio->setEnabled(false);
		dpi_radio->setChecked(true);
		updateSizeControlsEnabled();
		return;
	}
	QImage preview(path);
	if (preview.isNull())
	{
		preview_image = QImage();
		preview_label->setPixmap(QPixmap());
		preview_label->setText(tr("Cannot load image"));
		paper_radio->setEnabled(false);
		dpi_radio->setChecked(true);
		updateSizeControlsEnabled();
		return;
	}
	preview_image = preview;
	auto const pixmap = QPixmap::fromImage(preview).scaled(
	    360, 220, Qt::KeepAspectRatio, Qt::SmoothTransformation);
	preview_label->setPixmap(pixmap);
	initializeSizeFromImage(preview);
}

void RasterImportDialog::initializeSizeFromImage(const QImage& image)
{
	double metadata_dpi = 0.0;
	if (image.dotsPerMeterX() > 0 && image.dotsPerMeterY() > 0)
	{
		auto const dpi_x = image.dotsPerMeterX() * 0.0254;
		auto const dpi_y = image.dotsPerMeterY() * 0.0254;
		auto const dpi = (dpi_x + dpi_y) / 2.0;
		if (dpi >= 10.0 && dpi <= 100000.0)
			metadata_dpi = dpi;
	}
	auto const dpi = metadata_dpi > 0.0 ? metadata_dpi : dpi_spin->value();
	dpi_spin->setValue(dpi);
	
	updating_paper_size = true;
	width_spin->setValue(image.width() * 25.4 / dpi);
	height_spin->setValue(image.height() * 25.4 / dpi);
	updating_paper_size = false;
	
	paper_radio->setEnabled(true);
	paper_radio->setChecked(true);
	updateSizeControlsEnabled();
	updatePaperDpiLabel();
}

void RasterImportDialog::updateSizeMode()
{
	updateSizeControlsEnabled();
	updatePaperDpiLabel();
}

void RasterImportDialog::updateSizeControlsEnabled()
{
	auto const has_image = !preview_image.isNull();
	paper_radio->setEnabled(has_image);
	dpi_spin->setEnabled(dpi_radio->isChecked());
	width_spin->setEnabled(has_image && paper_radio->isChecked());
	height_spin->setEnabled(has_image && paper_radio->isChecked());
}

void RasterImportDialog::updatePaperWidth()
{
	if (updating_paper_size || preview_image.isNull())
		return;
	updating_paper_size = true;
	height_spin->setValue(width_spin->value() * preview_image.height() / preview_image.width());
	updating_paper_size = false;
	updatePaperDpiLabel();
}

void RasterImportDialog::updatePaperHeight()
{
	if (updating_paper_size || preview_image.isNull())
		return;
	updating_paper_size = true;
	width_spin->setValue(height_spin->value() * preview_image.width() / preview_image.height());
	updating_paper_size = false;
	updatePaperDpiLabel();
}

void RasterImportDialog::updatePaperDpiLabel()
{
	if (preview_image.isNull() || width_spin->value() <= 0.0)
	{
		paper_dpi_label->clear();
		return;
	}
	auto const dpi = preview_image.width() * 25.4 / width_spin->value();
	paper_dpi_label->setText(tr("≈ %1 dpi").arg(dpi, 0, 'f', 1));
}

double RasterImportDialog::resolveDpi(const QImage& image) const
{
	if (dpi_radio->isChecked())
		return dpi_spin->value();
	if (paper_radio->isChecked() && width_spin->value() > 0.0 && image.width() > 0)
		return image.width() * 25.4 / width_spin->value();
	return 0.0;
}

void RasterImportDialog::updateSymbolSetList()
{
	auto const scale = scale_combo->currentText();
	if (scale.toInt() == 0)
	{
		analyze_button->setEnabled(false);
		symbol_set_list->setEnabled(false);
		return;
	}
	analyze_button->setEnabled(true);
	symbol_set_list->setEnabled(true);
	symbol_set_list->clear();
	
	auto* item = new QListWidgetItem(tr("Empty symbol set"));
	item->setData(Qt::UserRole, QVariant(QString{}));
	item->setIcon(QIcon(QStringLiteral(":/images/new.png")));
	symbol_set_list->addItem(item);
	
	QIcon const control(QStringLiteral(":/images/control.png"));
	auto const it = symbol_set_map.find(scale);
	if (it != symbol_set_map.end())
	{
		for (auto const& symbol_set : it->second)
		{
			item = new QListWidgetItem(symbol_set.completeBaseName());
			item->setData(Qt::UserRole, symbol_set.canonicalFilePath());
			item->setIcon(control);
			symbol_set_list->addItem(item);
		}
	}
	
	if (!symbol_set_matching->isChecked())
	{
		for (auto other = symbol_set_map.begin(); other != symbol_set_map.end(); ++other)
		{
			if (other->first == scale)
				continue;
			auto const is_scale = other->first.toInt() > 0;
			QString remark = QStringLiteral(" (");
			if (is_scale)
				remark += QStringLiteral("1 : ");
			remark += other->first;
			remark += QLatin1Char(')');
			for (auto const& symbol_set : other->second)
			{
				QString label = symbol_set.completeBaseName();
				label += remark;
				item = new QListWidgetItem(label);
				item->setData(Qt::UserRole, symbol_set.canonicalFilePath());
				item->setIcon(control);
				symbol_set_list->addItem(item);
			}
		}
	}
	
	load_from_file_item = new QListWidgetItem(tr("Load symbol set from a file..."));
	load_from_file_item->setData(Qt::UserRole, QVariant::fromValue<void*>(nullptr));
	load_from_file_item->setIcon(QIcon(QStringLiteral(":/images/open.png")));
	symbol_set_list->addItem(load_from_file_item);
	
	symbol_set_list->setCurrentRow(symbol_set_list->count() > 1 ? 1 : 0);
}

void RasterImportDialog::symbolSetDoubleClicked(QListWidgetItem* item)
{
	symbol_set_list->setCurrentItem(item);
	if (item != load_from_file_item)
		return;
	auto const path = showSymbolSetFileDialog();
	if (!path.isEmpty())
		load_from_file_item->setData(Qt::UserRole, path);
}

QString RasterImportDialog::showSymbolSetFileDialog()
{
	QString filter;
	QString extensions;
	for (auto format : FileFormats.formats())
	{
		if (!format->supportsFileOpen())
			continue;
		if (filter.isEmpty())
		{
			filter = format->filter();
			extensions = QLatin1String("*.") + format->fileExtensions().join(QStringLiteral(" *."));
		}
		else
		{
			filter = filter + QLatin1String(";;") + format->filter();
			extensions = extensions + QLatin1String(" *.") + format->fileExtensions().join(QStringLiteral(" *."));
		}
	}
	QString const filters = tr("All symbol set files") + QLatin1String(" (") + extensions + QLatin1String(");;")
	                        + filter + QLatin1String(";;") + tr("All files") + QLatin1String(" (*.*)");
	auto const directory = QSettings().value(QStringLiteral("openFileDirectory"), QDir::homePath()).toString();
	auto const path = QFileInfo(FileDialog::getOpenFileName(this, tr("Load symbol set from a file..."), directory, filters)).canonicalFilePath();
	return path;
}

void RasterImportDialog::analyzeClicked()
{
	auto const path = image_edit->text().trimmed();
	if (path.isEmpty())
	{
		QMessageBox::warning(this, tr("Import raster map"), tr("Select a raster image first."));
		return;
	}
	updateImagePreview();
	QImage loaded_image = preview_path == path ? preview_image : QImage(path);
	if (loaded_image.isNull())
	{
		QMessageBox::warning(this, tr("Import raster map"), tr("Cannot load image:\n%1").arg(path));
		return;
	}
	auto const resolved_dpi = resolveDpi(loaded_image);
	if (!(resolved_dpi > 0.0) || !std::isfinite(resolved_dpi))
	{
		QMessageBox::warning(this, tr("Import raster map"), tr("Enter a valid image resolution or paper size."));
		return;
	}
	
	auto const scale = scale_combo->currentText().toUInt();
	if (scale == 0)
	{
		QMessageBox::warning(this, tr("Import raster map"), tr("Enter a valid map scale."));
		return;
	}
	
	auto* current_item = symbol_set_list->currentItem();
	QString symbol_set_path;
	if (current_item == load_from_file_item)
	{
		symbol_set_path = showSymbolSetFileDialog();
		if (symbol_set_path.isEmpty())
			return;
		load_from_file_item->setData(Qt::UserRole, symbol_set_path);
	}
	else if (current_item)
		symbol_set_path = current_item->data(Qt::UserRole).toString();
	if (symbol_set_path.isEmpty())
	{
		QMessageBox::warning(this, tr("Import raster map"), tr("Choose a symbol set."));
		return;
	}
	
	RasterImportProgressDialog progress_dialog(this);
	progress_dialog.setProgress(0, tr("Loading symbol set..."));
	
	auto new_map = std::make_unique<Map>();
	auto importer = FileFormats.makeImporter(symbol_set_path, *new_map, nullptr);
	if (!importer)
	{
		progress_dialog.finish();
		QMessageBox::warning(this, tr("Import raster map"),
		                     tr("Cannot open symbol set:\n%1").arg(symbol_set_path));
		return;
	}
	importer->setLoadSymbolsOnly(true);
	if (!importer->doImport())
	{
		progress_dialog.finish();
		auto const message = importer->warnings().empty() ? tr("Unknown error") : importer->warnings().back();
		QMessageBox::warning(this, tr("Import raster map"),
		                     tr("Cannot open symbol set:\n%1\n\n%2").arg(symbol_set_path, message));
		return;
	}
	if (new_map->getScaleDenominator() != scale)
	{
		auto const factor = double(new_map->getScaleDenominator()) / double(scale);
		new_map->scaleAllSymbols(factor);
		new_map->setScaleDenominator(scale);
	}
	for (int i = new_map->getNumSymbols(); i > 0; i = qMin(i, new_map->getNumSymbols()))
	{
		--i;
		auto* symbol = new_map->getSymbol(i);
		if (symbol->isHidden() && !new_map->existsObjectWithSymbol(symbol))
			new_map->deleteSymbol(i);
	}
	
	if (!import_objects_check->isChecked())
	{
		// Underlay-only: add the image template and finish, so that objects can
		// be added individually later (e.g. with the Import objects tool).
		progress_dialog.setProgress(50, tr("Preparing the map template..."));
		QString error;
		auto temp = createImageTemplate(path, *new_map, resolved_dpi, &error);
		if (!temp)
		{
			progress_dialog.finish();
			QMessageBox::warning(this, windowTitle(),
			                     tr("Cannot load image as template:\n%1\n\n%2").arg(path, error));
			return;
		}
		new_map->addTemplate(-1, std::move(temp));
		source_image = loaded_image;
		image_dpi = resolved_dpi;
		map = std::move(new_map);
		progress_dialog.finish();
		saveSettings();
		QDialog::accept();
		return;
	}
	
	// The image is prepared once: the reference color suggestions, the
	// reference colors dialog and the final color analysis all work on it.
	auto const remove_lines = remove_north_lines_check->isChecked();
	progress_dialog.setProgress(5, remove_lines ? tr("Removing magnetic north lines...")
	                                            : tr("Preparing color references..."));
	QImage analysis_image = RasterMapImporter::prepareImage(loaded_image);
	if (remove_lines)
		RasterMapImporter::removeNorthLines(analysis_image);
	progress_dialog.setProgress(10, tr("Collecting reference colors..."));
	auto const palette_colors = RasterMapImporter::referencePalette(*new_map);
	auto const suggested_references = RasterMapImporter::suggestReferences(
	    analysis_image, *new_map, false, [&progress_dialog](int percent, const QString& message) {
		progress_dialog.setProgress(10 + percent * 20 / 100, message);
	});
	progress_dialog.finish();
	
	QList<RasterMapImporter::ColorReference> references;
	{
		RasterReferenceDialog reference_dialog(analysis_image, palette_colors, suggested_references, this);
		if (reference_dialog.exec() != QDialog::Accepted)
			return;
		references = reference_dialog.references();
	}
	
	progress_dialog.setProgress(30, tr("Analyzing image colors..."));
	RasterMapImporter analysis(analysis_image, *new_map, resolved_dpi, [&progress_dialog](int percent, const QString& message) {
		progress_dialog.setProgress(30 + percent * 45 / 100, message);
	}, false, references);
	
	auto const& colors = analysis.colors();
	if (colors.isEmpty())
	{
		progress_dialog.finish();
		QMessageBox::warning(this, tr("Import raster map"),
		                     tr("No colors of the image match the colors of the selected symbol set."));
		return;
	}
	
	progress_dialog.setProgress(77, tr("Preparing the map template..."));
	QString template_error;
	auto temp = createImageTemplate(path, *new_map, resolved_dpi, &template_error);
	if (!temp)
	{
		progress_dialog.finish();
		QMessageBox::warning(this, tr("Import raster map"),
		                     tr("Cannot load image as template:\n%1\n\n%2").arg(path, template_error));
		return;
	}
	auto* templ = temp.get();
	new_map->addTemplate(-1, std::move(temp));
	
	QList<RasterMapImporter::ColorMapping> mappings;
	mappings.reserve(colors.size());
	for (auto const& color : colors)
	{
		RasterMapImporter::ColorMapping mapping;
		mapping.color = color.rgb;
		mapping.area_symbol = color.default_area_symbol;
		mapping.line_symbol = color.default_line_symbol;
		mapping.hatch_symbol = color.default_hatch_symbol;
		mappings.append(mapping);
	}
	
	progress_dialog.setProgress(80, tr("Importing map objects..."));
	analysis.createObjects(*new_map, *templ, mappings, [&progress_dialog](int percent, const QString& message) {
		progress_dialog.setProgress(80 + percent * 18 / 100, message);
	});
	
	source_image = loaded_image;
	image_dpi = resolved_dpi;
	map = std::move(new_map);
	progress_dialog.finish();
	
	saveSettings();
	QDialog::accept();
}

void RasterImportDialog::loadSymbolSetMap()
{
	loadSymbolSetDir(QDir(QDir::homePath() + QLatin1String("/my symbol sets")));
	auto const locations = QDir::searchPaths(QLatin1String("data"));
	for (auto const& symbol_set_dir : locations)
		loadSymbolSetDir(QDir(symbol_set_dir + QLatin1String("/symbol sets")));
}

void RasterImportDialog::loadSymbolSetDir(const QDir& symbol_set_dir)
{
	auto const subdirs = symbol_set_dir.entryList(
	    QDir::Dirs | QDir::Hidden | QDir::NoSymLinks | QDir::NoDotAndDotDot, QDir::NoSort);
	for (auto const& dir_name : subdirs)
	{
		QDir subdir(symbol_set_dir);
		if (!subdir.cd(dir_name))
			continue;
		QStringList symbol_set_filters;
		for (auto format : FileFormats.formats())
		{
			if (format->supportsFileOpen())
				symbol_set_filters << QStringList(format->fileExtensions()).replaceInStrings(
				                          QRegExp(QString(QLatin1Char{'^'})), QStringLiteral("*."));
		}
		subdir.setNameFilters(symbol_set_filters);
		auto const symbol_set_files = subdir.entryInfoList(
		    QDir::Files | QDir::Hidden | QDir::NoSymLinks | QDir::NoDotAndDotDot, QDir::Name);
		auto item = symbol_set_map.emplace(dir_name, QFileInfoList{}).first;
		item->second.append(symbol_set_files);
	}
}

}  // namespace OpenOrienteering
