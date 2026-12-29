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

#ifndef OPENORIENTEERING_RASTER_REFERENCE_DIALOG_H
#define OPENORIENTEERING_RASTER_REFERENCE_DIALOG_H

#include <QDialog>
#include <QHash>
#include <QImage>
#include <QList>
#include <QPair>
#include <QPoint>
#include <QRgb>
#include <QVector>

#include "import/raster_map_importer.h"

class QGridLayout;
class QLabel;
class QPushButton;
class QScrollArea;
class QWidget;

namespace OpenOrienteering {

class ColorSquare;
class ReferenceImageView;


/**
 * Dialog for assigning reference colors of the raster image to the colors of
 * the symbol set palette.
 *
 * The palette colors are shown as squares labeled with the number of a
 * representative symbol; next to each color there is a row of sample squares.
 * A sample square is filled with the color found under the crosshair in the
 * center of the zoomable map view. The image is shown after magnetic north
 * line removal, so that samples are taken from the pixels which will actually
 * be classified.
 */
class RasterReferenceDialog : public QDialog
{
Q_OBJECT
public:
	RasterReferenceDialog(const QImage& image,
	                      const QList<RasterMapImporter::PaletteColor>& palette,
	                      const QList<RasterMapImporter::ColorReference>& initial_references,
	                      QWidget* parent = nullptr);
	~RasterReferenceDialog() override;
	
	/** Returns the reference colors currently assigned to the palette colors. */
	QList<RasterMapImporter::ColorReference> references() const;
	
	/** Returns the image pixel which is currently under the crosshair. */
	QPoint pixelUnderCrosshair() const;
	
	/** Moves the map so that the given image pixel is under the crosshair. */
	void centerOnPixel(const QPoint& pixel);
	
	/** Number of sample squares per palette color. */
	static constexpr int slot_count = 6;
	
protected slots:
	void zoomInClicked();
	void zoomOutClicked();
	void zoomFitClicked();
	void pickClicked();
	void removeClicked();
	void assignClicked();
	void resetClicked();
	
private:
	struct SlotState
	{
		bool filled = false;
		QRgb sample = 0;
		QPoint position;
		bool has_position = false;
	};
	
	void swatchClicked(int palette_index);
	void slotClicked(int palette_index, int slot_index);
	void unmatchedClicked(int unmatched_index);
	void clearSlot(int palette_index, int slot_index);
	void removeColorEverywhere(QRgb color, int except_palette, int except_slot);
	void loadSuggested();
	void updateCounts();
	void updateVisuals();
	void updateButtons();
	void updateViewLabels();
	void updateStatus(const QString& text);
	void rebuildUnmatched();
	QPoint colorPosition(QRgb color);
	QString slotTooltip(int palette_index, int slot_index) const;
	
	QImage image;
	QList<RasterMapImporter::PaletteColor> palette;
	QList<RasterMapImporter::ColorReference> default_references;
	QVector<QVector<SlotState>> slot_states;
	QVector<ColorSquare*> swatches;
	QVector<QVector<ColorSquare*>> slot_widgets;
	QVector<ColorSquare*> unmatched_squares;
	
	QHash<QRgb, int> color_counts;
	QHash<QRgb, QPoint> color_positions;
	QList<int> match_counts;
	QList<QPair<QRgb, int>> unmatched_colors;
	qint64 total_pixels = 0;
	qint64 matched_pixels = 0;
	
	int selected_palette = -1;
	int selected_slot = -1;
	int selected_unmatched = -1;
	
	ReferenceImageView* view;
	QScrollArea* palette_scroll;
	QScrollArea* unmatched_scroll;
	QWidget* unmatched_container;
	QGridLayout* unmatched_layout = nullptr;
	QLabel* hint_label;
	QLabel* message_label;
	QLabel* unmatched_label;
	QLabel* status_label;
	QLabel* zoom_label;
	QPushButton* pick_button;
	QPushButton* remove_button;
	QPushButton* assign_button;
	QPushButton* reset_button;
};


}  // namespace OpenOrienteering

#endif  // OPENORIENTEERING_RASTER_REFERENCE_DIALOG_H
