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

#ifndef OPENORIENTEERING_RASTER_MAP_IMPORTER_T_H
#define OPENORIENTEERING_RASTER_MAP_IMPORTER_T_H

#include <QObject>


/**
 * @test Tests RasterMapImporter.
 */
class RasterMapImporterTest : public QObject
{
	Q_OBJECT
	
private slots:
	void initTestCase();
	void forestSampleTest();
	void completeMapTest();
	void dialogSmokeTest();
	void dialogImportFlowTest();
	void dialogPaperSizeTest();
	void dialogUnderlayOnlyTest();
	void northLineRemovalTest();
	void northLineExtractionTest();
	void colorQuantizationTest();
	void regionExtractionTest();
	void lineExtractionTest();
	void fullImportLineTest();
	void fullImportLineSymbolTest();
	void fullImportFootprintTest();
	void fullImportLineClusterTest();
	void fullImportLineFallbackTest();
	void referenceDialogTest();
	void referenceColorsTest();
	void isspromReferencePaletteTest();
	void combinedPartSymbolsTest();
	void progressReportingTest();
};

#endif // OPENORIENTEERING_RASTER_MAP_IMPORTER_T_H
