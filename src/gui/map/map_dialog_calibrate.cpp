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


#include "map_dialog_calibrate.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QVBoxLayout>

#include "core/georeferencing.h"
#include "core/map.h"
#include "templates/template.h"
#include "gui/util_gui.h"

namespace OpenOrienteering {

CalibrateMapScaleDialog::CalibrateMapScaleDialog(QWidget* parent, Map* map, double measured_meters)
 : QDialog(parent, Qt::WindowSystemMenuHint | Qt::WindowTitleHint)
 , measured_meters(measured_meters)
{
	setWindowTitle(tr("Calibrate map scale"));
	
	auto* layout = new QFormLayout();
	layout->addRow(Util::Headline::create(tr("Measured distance")));
	
	auto* measured_label = new QLabel(tr("%1 m (as currently measured on the map)").arg(QLocale().toString(measured_meters, 'f', 2)));
	layout->addRow(tr("Measured:"), measured_label);
	
	actual_distance_spin = new QDoubleSpinBox();
	actual_distance_spin->setObjectName(QStringLiteral("actualDistanceSpin"));
	actual_distance_spin->setDecimals(2);
	actual_distance_spin->setRange(0.01, 10000000.0);
	actual_distance_spin->setSuffix(tr(" m"));
	actual_distance_spin->setValue(measured_meters);
	layout->addRow(tr("Actual distance:"), actual_distance_spin);
	
	factor_label = new QLabel();
	factor_label->setObjectName(QStringLiteral("factorLabel"));
	layout->addRow(tr("Correction:"), factor_label);
	
	layout->addItem(Util::SpacerItem::create(this));
	layout->addRow(Util::Headline::create(tr("What to scale")));
	
	symbols_check = new QCheckBox(tr("Scale symbol sizes"));
	if (map->getNumSymbols() > 0)
		symbols_check->setChecked(false);
	else
		symbols_check->setEnabled(false);
	layout->addRow(symbols_check);
	
	objects_check = new QCheckBox(tr("Scale map objects"));
	if (map->getNumObjects() > 0)
		objects_check->setChecked(true);
	else
		objects_check->setEnabled(false);
	layout->addRow(objects_check);
	
	georeferencing_check = new QCheckBox(tr("Adjust georeferencing reference point"));
	if (map->getGeoreferencing().getState() == Georeferencing::Geospatial)
		georeferencing_check->setChecked(true);
	else
		georeferencing_check->setEnabled(false);
	layout->addRow(georeferencing_check);
	
	templates_check = new QCheckBox(tr("Scale non-georeferenced templates (e.g. the imported image)"));
	bool have_non_georeferenced_template = false;
	for (int i = 0; i < map->getNumTemplates() && !have_non_georeferenced_template; ++i)
		have_non_georeferenced_template = !map->getTemplate(i)->isTemplateGeoreferenced();
	for (int i = 0; i < map->getNumClosedTemplates() && !have_non_georeferenced_template; ++i)
		have_non_georeferenced_template = !map->getClosedTemplate(i)->isTemplateGeoreferenced();
	if (have_non_georeferenced_template)
		templates_check->setChecked(true);
	else
		templates_check->setEnabled(false);
	layout->addRow(templates_check);
	
	auto* note = new QLabel(tr("The map scale (1 : %1) is kept unchanged. "
	                           "The undo history is cleared when map objects are scaled.").arg(map->getScaleDenominator()));
	note->setWordWrap(true);
	layout->addRow(note);
	
	auto* button_box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, Qt::Horizontal);
	ok_button = button_box->button(QDialogButtonBox::Ok);
	
	auto* box_layout = new QVBoxLayout();
	box_layout->addLayout(layout);
	box_layout->addItem(Util::SpacerItem::create(this));
	box_layout->addStretch();
	box_layout->addWidget(button_box);
	setLayout(box_layout);
	
	connect(actual_distance_spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &CalibrateMapScaleDialog::updateWidgets);
	connect(button_box, &QDialogButtonBox::accepted, this, &QDialog::accept);
	connect(button_box, &QDialogButtonBox::rejected, this, &QDialog::reject);
	
	updateWidgets();
}

double CalibrateMapScaleDialog::correctionFactor() const
{
	if (measured_meters <= 0.0)
		return 1.0;
	return actual_distance_spin->value() / measured_meters;
}

bool CalibrateMapScaleDialog::scaleSymbols() const
{
	return symbols_check->isChecked();
}

bool CalibrateMapScaleDialog::scaleObjects() const
{
	return objects_check->isChecked();
}

bool CalibrateMapScaleDialog::adjustGeoreferencing() const
{
	return georeferencing_check->isChecked();
}

bool CalibrateMapScaleDialog::scaleTemplates() const
{
	return templates_check->isChecked();
}

void CalibrateMapScaleDialog::updateWidgets()
{
	auto const factor = correctionFactor();
	auto const percent = (factor - 1.0) * 100.0;
	factor_label->setText(tr("x %1 (%2 %)").arg(QLocale().toString(factor, 'f', 4), QLocale().toString(percent, 'f', 2)));
	ok_button->setEnabled(measured_meters > 0.0 && actual_distance_spin->value() > 0.0);
}

}  // namespace OpenOrienteering
