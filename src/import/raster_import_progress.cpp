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

#include "import/raster_import_progress.h"

#include <QtGlobal>
#include <QApplication>
#include <QEventLoop>

namespace OpenOrienteering {

RasterImportProgressDialog::RasterImportProgressDialog(QWidget* parent)
 : QProgressDialog(parent)
{
	setWindowTitle(tr("Import raster map"));
	setLabelText(tr("Importing..."));
	setCancelButton(nullptr);
	setWindowModality(Qt::WindowModal);
	setRange(0, 100);
	setMinimumDuration(0);
	setAutoClose(false);
	setAutoReset(false);
	setMinimumWidth(420);
	setValue(0);
}

void RasterImportProgressDialog::setProgress(int value, const QString& message)
{
	if (!message.isEmpty() && message != labelText())
		setLabelText(message);
	setValue(qBound(0, value, 100));
	if (!isVisible())
		show();
	QApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 100);
}

void RasterImportProgressDialog::finish()
{
	setValue(maximum());
	QApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 100);
	hide();
}


}  // namespace OpenOrienteering
