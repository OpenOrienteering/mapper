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


#ifndef OPENORIENTEERING_MAP_DIALOG_CALIBRATE_H
#define OPENORIENTEERING_MAP_DIALOG_CALIBRATE_H

#include <QDialog>
#include <QObject>

class QCheckBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QWidget;

namespace OpenOrienteering {

class Map;


/**
 * Dialog for correcting the map's real-world size based on a measured distance.
 *
 * The map scale denominator is preserved: instead, all map content
 * (objects, non-georeferenced templates, optionally symbols/georeferencing)
 * is stretched by the selected correction factor.
 */
class CalibrateMapScaleDialog : public QDialog
{
Q_OBJECT
public:
	CalibrateMapScaleDialog(QWidget* parent, Map* map, double measured_meters);
	
	/// Ratio actual distance / measured distance.
	double correctionFactor() const;
	
	bool scaleSymbols() const;
	bool scaleObjects() const;
	bool adjustGeoreferencing() const;
	bool scaleTemplates() const;
	
private slots:
	void updateWidgets();
	
private:
	QDoubleSpinBox* actual_distance_spin;
	QLabel* factor_label;
	QCheckBox* symbols_check;
	QCheckBox* objects_check;
	QCheckBox* georeferencing_check;
	QCheckBox* templates_check;
	QPushButton* ok_button;
	
	double measured_meters;
};


}  // namespace OpenOrienteering

#endif
