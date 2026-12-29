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

#ifndef OPENORIENTEERING_RASTER_IMPORT_PROGRESS_H
#define OPENORIENTEERING_RASTER_IMPORT_PROGRESS_H

#include <QObject>
#include <QProgressDialog>
#include <QString>

class QWidget;

namespace OpenOrienteering {


/**
 * Progress dialog for the raster map import.
 *
 * The import work is done synchronously in the GUI thread. This dialog
 * repaints itself and processes pending events whenever progress is reported,
 * so that the user can see that the application is still working.
 */
class RasterImportProgressDialog : public QProgressDialog
{
Q_OBJECT
public:
	explicit RasterImportProgressDialog(QWidget* parent);
	
	/**
	 * Shows the dialog (if hidden), updates the message and progress, and
	 * processes pending paint events.
	 *
	 * @param value   The progress, from 0 (not started) to 100 (finished).
	 * @param message The text to be shown as a label, or an empty string to keep it.
	 */
	void setProgress(int value, const QString& message = QString());
	
	/// Processes pending paint events, closes the dialog and hides it.
	void finish();
};


}  // namespace OpenOrienteering

#endif  // OPENORIENTEERING_RASTER_IMPORT_PROGRESS_H
