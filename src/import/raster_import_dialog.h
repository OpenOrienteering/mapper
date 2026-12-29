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

#ifndef OPENORIENTEERING_RASTER_IMPORT_DIALOG_H
#define OPENORIENTEERING_RASTER_IMPORT_DIALOG_H

#include <map>
#include <memory>

#include <QDialog>
#include <QFileInfoList>
#include <QImage>
#include <QList>
#include <QString>

#include "import/raster_map_importer.h"

class QCheckBox;
class QComboBox;
class QDir;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QRadioButton;
class QWidget;

namespace OpenOrienteering {

class Map;
class Symbol;


/**
 * Wizard for importing a raster map image as a new vector map.
 *
 * The wizard selects the image, map scale, symbol set and image resolution,
 * lets the user assign the reference colors of the image, and imports the map
 * with the symbols suggested for each color. When the automatic import is
 * turned off (or for Mode::UnderlayOnly), the wizard only creates the map
 * with the image template, so that objects can be added later, e.g. with the
 * Import objects tool.
 */
class RasterImportDialog : public QDialog
{
Q_OBJECT
public:
	enum class Mode
	{
		/// Import the map objects automatically, unless the user turns it off.
		FullImport,
		/// Only add the image as the map template (underlay).
		UnderlayOnly
	};
	
	explicit RasterImportDialog(QWidget* parent = nullptr);
	RasterImportDialog(Mode mode, QWidget* parent = nullptr);
	~RasterImportDialog() override;
	
	/** Returns the imported map, including the image template and its objects. */
	std::unique_ptr<Map> takeMap();
	
	Mode mode() const { return dialog_mode; }
	QImage image() const;
	double dpi() const;
	
protected slots:
	void browseImage();
	void updateImagePreview();
	void analyzeClicked();
	void updateImportMode();
	void updateSymbolSetList();
	void symbolSetDoubleClicked(QListWidgetItem* item);
	void updateSizeMode();
	void updatePaperWidth();
	void updatePaperHeight();
	void updatePaperDpiLabel();
	
protected:
	struct SymbolSetKeyCompare
	{
		bool operator()(const QString& a, const QString& b) const
		{
			bool ok1, ok2;
			int a_int = a.toInt(&ok1);
			int b_int = b.toInt(&ok2);
			if (ok1)
			{
				if (ok2)
					return a_int < b_int;
				return true;
			}
			if (ok2)
				return false;
			return a.compare(b);
		}
	};
	
	typedef std::map<QString, QFileInfoList, SymbolSetKeyCompare> SymbolSetMap;
	
	void loadSymbolSetMap();
	void loadSymbolSetDir(const QDir& symbol_set_dir);
	QString showSymbolSetFileDialog();
	double resolveDpi(const QImage& image) const;
	void initializeSizeFromImage(const QImage& image);
	void updateSizeControlsEnabled();
	void saveSettings() const;
	
private:
	Mode dialog_mode;
	SymbolSetMap symbol_set_map;
	
	QLabel* intro_label;
	QLineEdit* image_edit;
	QPushButton* browse_button;
	QLabel* preview_label;
	QRadioButton* dpi_radio;
	QRadioButton* paper_radio;
	QDoubleSpinBox* dpi_spin;
	QDoubleSpinBox* width_spin;
	QDoubleSpinBox* height_spin;
	QLabel* paper_dpi_label;
	bool updating_paper_size = false;
	QString preview_path;
	QImage preview_image;
	QComboBox* scale_combo;
	QListWidget* symbol_set_list;
	QListWidgetItem* load_from_file_item;
	QCheckBox* symbol_set_matching;
	QCheckBox* remove_north_lines_check;
	QCheckBox* import_objects_check;
	QPushButton* analyze_button;
	
	QImage source_image;
	double image_dpi = 300.0;
	std::unique_ptr<Map> map;
};


}  // namespace OpenOrienteering

#endif  // OPENORIENTEERING_RASTER_IMPORT_DIALOG_H
